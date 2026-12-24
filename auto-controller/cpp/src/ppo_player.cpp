#include "ondos/auto_controller/ppo_player.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <utility>

#include "ondos/auto_controller/action_scaling.h"

namespace ondos::auto_controller {
namespace {

// TrainEnv draws its physics from the seed; the mazes and the random part of the actions come from other numbers.
constexpr std::uint64_t kActionSeedOffset = 1'000'000;

using Action = std::array<float, kActionCount>;

Action random_action(const float* mean, const ActionStd& log_std, TrainRandom& random) {
  Action action{};
  for (std::size_t axis = 0; axis < kActionCount; ++axis) {
    action[axis] = static_cast<float>(
        random.normal(static_cast<double>(mean[axis]), std::exp(static_cast<double>(log_std[axis]))));
  }
  return action;
}

TargetTiltDeg command_of(const Action& action, double max_tilt_deg) {
  const NormalizedAction limited{std::clamp(static_cast<double>(action[0]), -1.0, 1.0),
                                 std::clamp(static_cast<double>(action[1]), -1.0, 1.0)};
  return to_target_tilt_deg(limited, max_tilt_deg, kFullTiltScalePct);
}

}  // namespace

PpoPlayer::PpoPlayer(const TrainEnvConfig& config, const std::vector<MazeGrid>& mazes,
                     const ObservationBuilder& builder, std::uint64_t seed)
    : mazes_(mazes), builder_(builder), env_(config, {}), random_(seed + kActionSeedOffset) {
  start_next_episode(seed);
}

void PpoPlayer::start_next_episode(std::optional<std::uint64_t> seed) {
  const TrainResetResult reset = start_episode(env_, mazes_[random_.index(mazes_.size())], seed);
  episode_.emplace(reset, [this](const std::array<double, 2>& action_deg) { return env_.step(action_deg); });
  network_input_ = network_input_of(episode_->input(), builder_);
  running_ = {};
}

Rollout PpoPlayer::play(const ActorCritic& network, std::size_t step_count, const PpoSettings& settings) {
  Rollout rollout;
  PlayedSteps steps;
  Mlp::Pass policy_pass;
  Mlp::Pass value_pass;
  const auto value_of = [&](const std::vector<float>& network_input) {
    network.value.forward(network_input.data(), 1, value_pass);
    return value_pass.outputs().front();
  };

  for (std::size_t i = 0; i < step_count; ++i) {
    network.policy.forward(network_input_.data(), 1, policy_pass);
    const float* mean = policy_pass.outputs().data();
    const Action action = random_action(mean, network.log_std, random_);
    rollout.rows.inputs.insert(rollout.rows.inputs.end(), network_input_.begin(), network_input_.end());
    rollout.rows.actions.insert(rollout.rows.actions.end(), action.begin(), action.end());
    rollout.rows.log_probabilities.push_back(log_probability(action.data(), mean, network.log_std));
    steps.values.push_back(value_of(network_input_));

    const CommandResult result = episode_->apply(command_of(action, env_.config().max_tilt_deg));
    network_input_ = network_input_of(episode_->input(), builder_);
    running_.reward += result.reward;
    ++running_.step_count;
    double reward = result.reward;
    if (result.is_out_of_time) {
      // The time limit is not a part of the game the network could learn: it counts as if the episode went on.
      reward += settings.discount * static_cast<double>(value_of(network_input_));
    }
    steps.rewards.push_back(static_cast<float>(reward));
    steps.is_episode_end.push_back(result.is_over());
    if (result.is_over()) {
      running_.reached_exit = result.reached_exit;
      rollout.episodes.push_back(running_);
      start_next_episode(std::nullopt);
    }
  }
  steps.last_value = value_of(network_input_);

  Advantages advantages = compute_advantages(steps, settings.discount, settings.advantage_decay);
  rollout.rows.advantages = std::move(advantages.advantages);
  rollout.rows.returns = std::move(advantages.returns);
  return rollout;
}

}  // namespace ondos::auto_controller
