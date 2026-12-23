#include "ondos/auto_controller/actor_critic.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace ondos::auto_controller {
namespace {

// The usual gains of PPO (Stable-Baselines3): a nearly constant first action, so the training starts without a habit.
const double kHiddenGain = std::sqrt(2.0);
constexpr double kActionGain = 0.01;
constexpr double kValueGain = 1.0;

constexpr float kHalfLogTwoPi = 0.918938533F;

std::vector<std::size_t> layer_sizes(const std::vector<std::size_t>& hidden_sizes, std::size_t output_count) {
  std::vector<std::size_t> sizes{kNetworkInputCount};
  sizes.insert(sizes.end(), hidden_sizes.begin(), hidden_sizes.end());
  sizes.push_back(output_count);
  return sizes;
}

Json hidden_sizes(const Mlp& network) {
  Json sizes = Json::array();
  for (std::size_t i = 0; i + 1 < network.layers().size(); ++i) {
    sizes.push_back(network.layers()[i].output_count);
  }
  return sizes;
}

template <typename Numbers>
void add(const Numbers& numbers, Numbers& sums) {
  std::transform(sums.begin(), sums.end(), numbers.begin(), sums.begin(), std::plus<>());
}

}  // namespace

const std::vector<std::string>& model_input_keys() {
  static const std::vector<std::string> kKeys = {"target_points_mm", "target_tilt_x_deg", "target_tilt_y_deg",
                                                 "tilt_x_deg",       "tilt_y_deg",        "vx_mm_s",
                                                 "vy_mm_s"};
  return kKeys;
}

std::vector<float> network_input_of(const ControllerInput& input, const ObservationBuilder& builder) {
  return network_input(builder.build(input.ball, input.platform, input.previous_command, input.target_points_mm),
                       model_input_keys());
}

Json ActorCritic::net_arch() const { return {{"pi", hidden_sizes(policy)}, {"vf", hidden_sizes(value)}}; }

ActorCritic::ActorCritic(const std::vector<std::size_t>& hidden_sizes)
    : policy(layer_sizes(hidden_sizes, kActionCount)), value(layer_sizes(hidden_sizes, 1)) {}

void ActorCritic::initialize(TrainRandom& random) {
  policy.initialize(random, kHiddenGain, kActionGain);
  value.initialize(random, kHiddenGain, kValueGain);
  log_std.fill(0.0F);
}

ActorCriticGradient::ActorCriticGradient(const ActorCritic& network)
    : policy(network.policy.parameters().size(), 0.0F), value(network.value.parameters().size(), 0.0F) {}

ActorCriticGradient& ActorCriticGradient::operator+=(const ActorCriticGradient& other) {
  add(other.policy, policy);
  add(other.value, value);
  add(other.log_std, log_std);
  return *this;
}

float log_probability(const float* action, const float* mean, const ActionStd& log_std) {
  float sum = 0.0F;
  for (std::size_t i = 0; i < kActionCount; ++i) {
    const float deviation = (action[i] - mean[i]) / std::exp(log_std[i]);
    sum -= 0.5F * deviation * deviation + log_std[i] + kHalfLogTwoPi;
  }
  return sum;
}

}  // namespace ondos::auto_controller
