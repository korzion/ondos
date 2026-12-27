#include "ondos/auto_controller/ppo_updater.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <utility>

#include "ondos/auto_controller/parallel.h"
#include "ondos/auto_controller/row_batches.h"

namespace ondos::auto_controller {
namespace {

constexpr double kAdamEpsilon = 1e-5;  // the usual value for PPO; torch.optim.Adam has 1e-8
constexpr double kStdDevFloor = 1e-8;  // against a division by 0 when all advantages are the same
constexpr double kNormFloor = 1e-6;
// The rows of an update are worked on in pieces of this size, whatever the number of threads is. The pieces are added
// in their order, so the same seed gives the same model on every number of threads.
constexpr std::size_t kRowsPerPiece = 256;

struct Normalisation {
  double mean = 0.0;
  double std_dev = 1.0;
};

// Mean and standard deviation of the advantages of an update; one row alone is not normalised.
Normalisation normalisation_of(const std::vector<float>& values, const std::vector<std::size_t>& row_numbers) {
  if (row_numbers.size() < 2) {
    return {};
  }
  const auto count = static_cast<double>(row_numbers.size());
  double sum = 0.0;
  for (const std::size_t row : row_numbers) {
    sum += static_cast<double>(values[row]);
  }
  const double mean = sum / count;
  double square_sum = 0.0;
  for (const std::size_t row : row_numbers) {
    const double deviation = static_cast<double>(values[row]) - mean;
    square_sum += deviation * deviation;
  }
  return {mean, std::sqrt(square_sum / (count - 1.0)) + kStdDevFloor};
}

// The rows row_numbers[begin ... end) of an update.
struct Piece {
  const PpoRows& rows;
  const std::vector<std::size_t>& row_numbers;
  std::size_t begin = 0;
  std::size_t end = 0;

  [[nodiscard]] std::size_t size() const { return end - begin; }
  [[nodiscard]] std::size_t row(std::size_t i) const { return row_numbers[begin + i]; }

  [[nodiscard]] std::vector<float> inputs() const {
    return selected_rows(rows.inputs, kNetworkInputCount, row_numbers.data() + begin, size());
  }
};

// Loss: value_loss_weight · mean (value - return)².
void add_value_gradient(const ActorCritic& network, const Piece& piece, const std::vector<float>& inputs,
                        double value_loss_weight, ActorCriticGradient& gradient) {
  Mlp::Pass pass;
  network.value.forward(inputs.data(), piece.size(), pass);
  std::vector<float> output_gradient(piece.size());
  const auto scale = static_cast<float>(2.0 * value_loss_weight / static_cast<double>(piece.row_numbers.size()));
  for (std::size_t i = 0; i < piece.size(); ++i) {
    output_gradient[i] = scale * (pass.outputs()[i] - piece.rows.returns[piece.row(i)]);
  }
  network.value.add_gradient(pass, std::move(output_gradient), gradient.value);
}

// Loss: -mean min(ratio · advantage, limited ratio · advantage); ratio is the probability of the action now, divided by
// its probability when it was played.
void add_policy_gradient(const ActorCritic& network, const Piece& piece, const std::vector<float>& inputs,
                         const Normalisation& normalisation, double clip_range, ActorCriticGradient& gradient) {
  Mlp::Pass pass;
  network.policy.forward(inputs.data(), piece.size(), pass);
  std::vector<float> output_gradient(piece.size() * kActionCount, 0.0F);
  for (std::size_t i = 0; i < piece.size(); ++i) {
    const std::size_t row = piece.row(i);
    const float* action = piece.rows.actions.data() + row * kActionCount;
    const float* mean = pass.outputs().data() + i * kActionCount;
    const double advantage =
        (static_cast<double>(piece.rows.advantages[row]) - normalisation.mean) / normalisation.std_dev;
    const double ratio = std::exp(static_cast<double>(log_probability(action, mean, network.log_std)) -
                                  static_cast<double>(piece.rows.log_probabilities[row]));
    const double limited_ratio = std::clamp(ratio, 1.0 - clip_range, 1.0 + clip_range);
    if (limited_ratio * advantage < ratio * advantage) {
      continue;  // the action is already as much more (or less) likely as one rollout may make it
    }
    const auto by_log_probability =
        static_cast<float>(-ratio * advantage / static_cast<double>(piece.row_numbers.size()));
    for (std::size_t axis = 0; axis < kActionCount; ++axis) {
      const float std_dev = std::exp(network.log_std[axis]);
      const float deviation = (action[axis] - mean[axis]) / std_dev;
      output_gradient[i * kActionCount + axis] = by_log_probability * deviation / std_dev;
      gradient.log_std[axis] += by_log_probability * (deviation * deviation - 1.0F);
    }
  }
  network.policy.add_gradient(pass, std::move(output_gradient), gradient.policy);
}

template <typename Numbers>
double square_sum(const Numbers& numbers) {
  return std::accumulate(numbers.begin(), numbers.end(), 0.0, [](double sum, float value) {
    return sum + static_cast<double>(value) * static_cast<double>(value);
  });
}

template <typename Numbers>
void scale(Numbers& numbers, float factor) {
  for (float& value : numbers) {
    value *= factor;
  }
}

// Shortens the whole gradient to max_norm when it is longer, so that one bad rollout cannot spoil the network.
void limit_norm(ActorCriticGradient& gradient, double max_norm) {
  const double norm =
      std::sqrt(square_sum(gradient.policy) + square_sum(gradient.value) + square_sum(gradient.log_std));
  const auto factor = static_cast<float>(std::min(1.0, max_norm / (norm + kNormFloor)));
  scale(gradient.policy, factor);
  scale(gradient.value, factor);
  scale(gradient.log_std, factor);
}

void append_numbers(const std::vector<float>& numbers, std::vector<float>& all) {
  all.insert(all.end(), numbers.begin(), numbers.end());
}

}  // namespace

void PpoRows::append(const PpoRows& other) {
  append_numbers(other.inputs, inputs);
  append_numbers(other.actions, actions);
  append_numbers(other.log_probabilities, log_probabilities);
  append_numbers(other.advantages, advantages);
  append_numbers(other.returns, returns);
}

Advantages compute_advantages(const PlayedSteps& steps, double discount, double advantage_decay) {
  const std::size_t count = steps.rewards.size();
  Advantages result;
  result.advantages.resize(count);
  result.returns.resize(count);
  double next_value = static_cast<double>(steps.last_value);
  double next_advantage = 0.0;
  for (std::size_t i = count; i-- > 0;) {
    if (steps.is_episode_end[i]) {
      next_value = 0.0;
      next_advantage = 0.0;
    }
    const auto value = static_cast<double>(steps.values[i]);
    const double surprise = static_cast<double>(steps.rewards[i]) + discount * next_value - value;
    next_advantage = surprise + discount * advantage_decay * next_advantage;
    next_value = value;
    result.advantages[i] = static_cast<float>(next_advantage);
    result.returns[i] = static_cast<float>(next_advantage + value);
  }
  return result;
}

PpoUpdater::PpoUpdater(ActorCritic& network, const PpoSettings& settings, std::size_t thread_count)
    : network_(network),
      settings_(settings),
      thread_count_(thread_count),
      policy_optimizer_(network.policy.parameters().size(), settings.learning_rate, kAdamEpsilon),
      log_std_optimizer_(kActionCount, settings.learning_rate, kAdamEpsilon),
      value_optimizer_(network.value.parameters().size(), settings.learning_rate, kAdamEpsilon) {}

ActorCriticGradient PpoUpdater::gradient(const PpoRows& rows, const std::vector<std::size_t>& row_numbers,
                                         bool is_policy_trained) const {
  const Normalisation normalisation = normalisation_of(rows.advantages, row_numbers);
  const std::size_t piece_count = (row_numbers.size() + kRowsPerPiece - 1) / kRowsPerPiece;
  std::vector<ActorCriticGradient> piece_gradients(piece_count, ActorCriticGradient(network_));
  parallel_for(piece_count, thread_count_, [&](std::size_t number) {
    const std::size_t begin = number * kRowsPerPiece;
    const Piece piece{rows, row_numbers, begin, std::min(begin + kRowsPerPiece, row_numbers.size())};
    const std::vector<float> inputs = piece.inputs();
    add_value_gradient(network_, piece, inputs, settings_.value_loss_weight, piece_gradients[number]);
    if (is_policy_trained) {
      add_policy_gradient(network_, piece, inputs, normalisation, settings_.clip_range, piece_gradients[number]);
    }
  });
  ActorCriticGradient total(network_);
  for (const ActorCriticGradient& piece_gradient : piece_gradients) {
    total += piece_gradient;
  }
  return total;
}

ActorCriticGradient PpoUpdater::update(const PpoRows& rows, const std::vector<std::size_t>& row_numbers,
                                       bool is_policy_trained) {
  ActorCriticGradient used = gradient(rows, row_numbers, is_policy_trained);
  limit_norm(used, settings_.max_gradient_norm);
  value_optimizer_.step(network_.value.parameters().data(), used.value.data());
  if (is_policy_trained) {
    policy_optimizer_.step(network_.policy.parameters().data(), used.policy.data());
    log_std_optimizer_.step(network_.log_std.data(), used.log_std.data());
  }
  return used;
}

void PpoUpdater::train(const PpoRows& rows, bool is_policy_trained, TrainRandom& random) {
  for (std::size_t epoch = 0; epoch < settings_.epochs; ++epoch) {
    for (const std::vector<std::size_t>& batch : shuffled_batches(rows.size(), settings_.batch_size, random)) {
      update(rows, batch, is_policy_trained);
    }
  }
}

}  // namespace ondos::auto_controller
