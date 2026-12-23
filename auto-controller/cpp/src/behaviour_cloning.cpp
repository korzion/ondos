#include "ondos/auto_controller/behaviour_cloning.h"

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>
#include <utility>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/adam.h"
#include "ondos/auto_controller/row_batches.h"

namespace ondos::auto_controller {
namespace {

constexpr double kAdamEpsilon = 1e-8;
constexpr std::size_t kMinRows = 2;  // one to train with and one to check with
constexpr double kValidationShare = 0.1;

// The rows of these numbers, next to each other in memory.
DemonstrationRows selected(const DemonstrationRows& rows, const std::vector<std::size_t>& row_numbers) {
  return {selected_rows(rows.inputs, kNetworkInputCount, row_numbers.data(), row_numbers.size()),
          selected_rows(rows.actions, kActionCount, row_numbers.data(), row_numbers.size())};
}

double mean_squared_error(const Mlp& policy, const DemonstrationRows& rows) {
  Mlp::Pass pass;
  policy.forward(rows.inputs.data(), rows.size(), pass);
  double sum = 0.0;
  for (std::size_t i = 0; i < rows.actions.size(); ++i) {
    const double error = static_cast<double>(pass.outputs()[i]) - static_cast<double>(rows.actions[i]);
    sum += error * error;
  }
  return sum / static_cast<double>(rows.actions.size());
}

// Loss: mean (action of the network - action of the row)², over the rows and both axes.
void train_batch(Mlp& policy, const DemonstrationRows& batch, Mlp::Pass& pass, Adam& optimizer) {
  policy.forward(batch.inputs.data(), batch.size(), pass);
  std::vector<float> output_gradient(batch.actions.size());
  const auto scale = static_cast<float>(2.0 / static_cast<double>(batch.actions.size()));
  for (std::size_t i = 0; i < output_gradient.size(); ++i) {
    output_gradient[i] = scale * (pass.outputs()[i] - batch.actions[i]);
  }
  std::vector<float> gradient(policy.parameters().size(), 0.0F);
  policy.add_gradient(pass, std::move(output_gradient), gradient);
  optimizer.step(policy.parameters().data(), gradient.data());
}

}  // namespace

std::size_t DemonstrationRows::size() const { return actions.size() / kActionCount; }

BcResult clone_behaviour(Mlp& policy, const DemonstrationRows& rows, const BcSettings& settings, TrainRandom& random) {
  if (rows.size() < kMinRows || rows.inputs.size() != rows.size() * kNetworkInputCount) {
    throw std::invalid_argument("behaviour cloning needs at least 2 rows, each with an observation and an action");
  }
  // The last rows are kept out, not random ones: rows next to each other are nearly the same, so random rows would
  // also be in the training.
  BcResult result;
  result.validation_row_count = std::max<std::size_t>(
      1, static_cast<std::size_t>(std::nearbyint(static_cast<double>(rows.size()) * kValidationShare)));
  const std::size_t training_row_count = rows.size() - result.validation_row_count;

  Adam optimizer(policy.parameters().size(), settings.learning_rate, kAdamEpsilon);
  Mlp::Pass pass;
  for (std::size_t epoch = 0; epoch < settings.epochs; ++epoch) {
    for (const std::vector<std::size_t>& batch : shuffled_batches(training_row_count, settings.batch_size, random)) {
      train_batch(policy, selected(rows, batch), pass, optimizer);
    }
  }

  std::vector<std::size_t> validation_rows(result.validation_row_count);
  std::iota(validation_rows.begin(), validation_rows.end(), training_row_count);
  result.validation_loss = mean_squared_error(policy, selected(rows, validation_rows));
  return result;
}

}  // namespace ondos::auto_controller
