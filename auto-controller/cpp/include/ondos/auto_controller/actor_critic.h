// ActorCritic: everything that training changes. The policy network gives the mean action (the action the AI Controller
// uses), log_std the size of the random part that PPO adds to try other actions, and the value network the reward PPO
// expects from an observation on. Only the policy network goes into the model file.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include "ondos/auto_controller/episode_stepper.h"
#include "ondos/auto_controller/mlp.h"
#include "ondos/auto_controller/observation_builder.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

constexpr std::size_t kActionCount = 2;  // x and y tilt
constexpr std::size_t kNetworkInputCount = 12;  // 3 route points of 2 numbers and 6 single values (IF-08)

using ActionStd = std::array<float, kActionCount>;

// The input_keys of the models trained here (see network_input()), in the order the saved models have.
[[nodiscard]] const std::vector<std::string>& model_input_keys();

// What a controller sees, as the network reads it: scaled and in the order of model_input_keys().
[[nodiscard]] std::vector<float> network_input_of(const ControllerInput& input, const ObservationBuilder& builder);

struct ActorCritic {
  // Two hidden layers in each network, as every model so far. All parameters are 0 before initialize().
  explicit ActorCritic(const std::vector<std::size_t>& hidden_sizes = {64, 64});

  // Random weights to start a training with; the mean action is near 0 for every observation.
  void initialize(TrainRandom& random);

  // The sizes of the hidden layers, saved with each model (D.5): {"pi": [64, 64], "vf": [64, 64]}, policy and value.
  [[nodiscard]] Json net_arch() const;

  Mlp policy;
  Mlp value;
  ActionStd log_std{};  // natural logarithm of the standard deviation, for each action
};

// The gradient of a loss by the parameters of an ActorCritic, or a sum of such gradients.
struct ActorCriticGradient {
  explicit ActorCriticGradient(const ActorCritic& network);

  ActorCriticGradient& operator+=(const ActorCriticGradient& other);

  std::vector<float> policy;
  std::vector<float> value;
  ActionStd log_std{};
};

// Logarithm of the probability density of an action, for normal distributions with these means.
[[nodiscard]] float log_probability(const float* action, const float* mean, const ActionStd& log_std);

}  // namespace ondos::auto_controller
