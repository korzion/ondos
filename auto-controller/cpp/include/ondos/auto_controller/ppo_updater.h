// PPO, the calculations (Schulman et al., 2017): how good each action was (advantages) and the updates of the network
// that make good actions more likely. The formulas and the default numbers are those of Stable-Baselines3 2.9.2, which
// trained the models before; tests/golden/training/ compares the two.
#pragma once

#include <cstddef>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/adam.h"
#include "ondos/auto_controller/train_random.h"

namespace ondos::auto_controller {

// STARTING VALUES, to be tuned with the trained models.
struct PpoSettings {
  double learning_rate = 1e-4;  // low, so the first updates keep what the start model learned
  std::size_t epochs = 10;  // how often the rows of one rollout are used
  std::size_t batch_size = 2048;
  double discount = 0.99;  // of the reward one step later ("gamma")
  double advantage_decay = 0.95;  // of the later steps in an advantage ("lambda")
  double clip_range = 0.2;  // an update changes the probability of an action by about this share at most
  double value_loss_weight = 0.5;
  double max_gradient_norm = 0.5;
};

// Steps of one environment in the order they were played.
struct PlayedSteps {
  std::vector<float> rewards;
  std::vector<float> values;  // of the value network, for the observation before each step
  std::vector<bool> is_episode_end;
  float last_value = 0.0F;  // for the observation after the last step; not used when that step ends an episode
};

struct Advantages {
  std::vector<float> advantages;  // how much better the step went than the value network expected
  std::vector<float> returns;  // what the value network should have said
};

[[nodiscard]] Advantages compute_advantages(const PlayedSteps& steps, double discount, double advantage_decay);

// What the updates learn from: one row per step.
struct PpoRows {
  std::vector<float> inputs;  // kNetworkInputCount numbers per row
  std::vector<float> actions;  // kActionCount numbers per row, before the limit to -1...1
  std::vector<float> log_probabilities;  // of the actions, when they were played
  std::vector<float> advantages;
  std::vector<float> returns;

  [[nodiscard]] std::size_t size() const { return returns.size(); }
  void append(const PpoRows& other);
};

class PpoUpdater {
 public:
  // network must outlive the updater; the updates change it.
  PpoUpdater(ActorCritic& network, const PpoSettings& settings, std::size_t thread_count);

  // One update with the rows of these numbers. Without is_policy_trained only the value network changes. Returns the
  // gradient that was used, after the limit max_gradient_norm.
  ActorCriticGradient update(const PpoRows& rows, const std::vector<std::size_t>& row_numbers, bool is_policy_trained);

  // The updates after one rollout: every epoch uses all rows once, in a new random order.
  void train(const PpoRows& rows, bool is_policy_trained, TrainRandom& random);

 private:
  [[nodiscard]] ActorCriticGradient gradient(const PpoRows& rows, const std::vector<std::size_t>& row_numbers,
                                             bool is_policy_trained) const;

  ActorCritic& network_;
  PpoSettings settings_;
  std::size_t thread_count_;
  Adam policy_optimizer_;
  Adam log_std_optimizer_;
  Adam value_optimizer_;
};

}  // namespace ondos::auto_controller
