// Comparison test of the training calculations with Python: the network, PPO of Stable-Baselines3 and BCTrainer
// (tests/golden/training/README.md).
#include <gtest/gtest.h>

#include <algorithm>
#include <cstddef>
#include <fstream>
#include <numeric>
#include <string>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/behaviour_cloning.h"
#include "ondos/auto_controller/ppo_updater.h"
#include "ondos/json.h"

namespace ondos::auto_controller {
namespace {

// One update changes a parameter by up to the learning rate: 1e-4 for PPO and 1e-3 for BC.
constexpr double kPpoParameterTolerance = 1e-6;
constexpr double kBcParameterTolerance = 1e-5;
constexpr double kValueTolerance = 1e-5;
constexpr double kGradientTolerance = 1e-6;
constexpr std::size_t kThreads = 2;

const Json& golden() {
  static const Json kData = [] {
    std::ifstream file(std::string(ONDOS_TRAINING_GOLDEN_DIR) + "/python_training_golden.json");
    return Json::parse(file);
  }();
  return kData;
}

// All numbers of nested lists, in their order.
void append_numbers(const Json& values, std::vector<float>& numbers) {
  if (values.is_number()) {
    numbers.push_back(values.get<float>());
    return;
  }
  for (const Json& value : values) {
    append_numbers(value, numbers);
  }
}

std::vector<float> numbers_of(const Json& values) {
  std::vector<float> numbers;
  append_numbers(values, numbers);
  return numbers;
}

// The parameters of a network in the order of Mlp::parameters(). The golden file has one row of weights per output.
std::vector<float> flat_parameters(const Json& layers, const Mlp& network) {
  std::vector<float> parameters(network.parameters().size());
  for (std::size_t i = 0; i < network.layers().size(); ++i) {
    const Mlp::Layer& layer = network.layers()[i];
    for (std::size_t output = 0; output < layer.output_count; ++output) {
      parameters[layer.biases_offset + output] = layers.at(i).at("biases").at(output).get<float>();
      for (std::size_t input = 0; input < layer.input_count; ++input) {
        parameters[layer.weight_index(output, input)] =
            layers.at(i).at("weights").at(output).at(input).get<float>();
      }
    }
  }
  return parameters;
}

ActorCritic network_from(const Json& parameters) {
  std::vector<std::size_t> hidden_sizes;
  const Json& layers = parameters.at("policy");
  for (std::size_t i = 0; i + 1 < layers.size(); ++i) {
    hidden_sizes.push_back(layers.at(i).at("biases").size());
  }
  ActorCritic network(hidden_sizes);
  network.policy.parameters() = flat_parameters(parameters.at("policy"), network.policy);
  network.value.parameters() = flat_parameters(parameters.at("value"), network.value);
  const std::vector<float> log_std = numbers_of(parameters.at("log_std"));
  std::copy(log_std.begin(), log_std.end(), network.log_std.begin());
  return network;
}

template <typename Numbers>
void expect_near(const Numbers& got, const std::vector<float>& expected, double tolerance, const std::string& what) {
  ASSERT_EQ(got.size(), expected.size()) << what;
  for (std::size_t i = 0; i < expected.size(); ++i) {
    EXPECT_NEAR(got[i], expected[i], tolerance) << what << ", number " << i;
  }
}

void expect_parameters(const ActorCritic& network, const Json& expected, double tolerance, const std::string& what) {
  expect_near(network.policy.parameters(), flat_parameters(expected.at("policy"), network.policy), tolerance,
              what + ", policy");
  expect_near(network.value.parameters(), flat_parameters(expected.at("value"), network.value), tolerance,
              what + ", value");
  expect_near(network.log_std, numbers_of(expected.at("log_std")), tolerance, what + ", log_std");
}

TEST(TrainingComparison, InputKeysAreInTheOrderOfPython) {
  EXPECT_EQ(Json(model_input_keys()), golden().at("input_keys"));
}

TEST(TrainingComparison, NetworkOutputsAndLogProbabilities) {
  const Json& data = golden().at("forward");
  const ActorCritic network = network_from(data.at("parameters"));
  const std::vector<float> inputs = numbers_of(data.at("inputs"));
  const std::vector<float> actions = numbers_of(data.at("actions"));
  const std::size_t rows = data.at("inputs").size();
  Mlp::Pass policy_pass;
  Mlp::Pass value_pass;
  network.policy.forward(inputs.data(), rows, policy_pass);
  network.value.forward(inputs.data(), rows, value_pass);

  expect_near(policy_pass.outputs(), numbers_of(data.at("means")), kValueTolerance, "mean");
  expect_near(value_pass.outputs(), numbers_of(data.at("values")), kValueTolerance, "value");
  std::vector<float> log_probabilities;
  for (std::size_t row = 0; row < rows; ++row) {
    log_probabilities.push_back(log_probability(actions.data() + row * kActionCount,
                                                policy_pass.outputs().data() + row * kActionCount, network.log_std));
  }
  expect_near(log_probabilities, numbers_of(data.at("log_probabilities")), kValueTolerance, "log probability");
}

TEST(TrainingComparison, Advantages) {
  const Json& data = golden().at("advantages");
  for (const Json& environment : data.at("environments")) {
    PlayedSteps steps;
    steps.rewards = numbers_of(environment.at("rewards"));
    steps.values = numbers_of(environment.at("values"));
    steps.is_episode_end = environment.at("is_episode_end").get<std::vector<bool>>();
    steps.last_value = environment.at("last_value").get<float>();
    const Advantages result =
        compute_advantages(steps, data.at("gamma").get<double>(), data.at("gae_lambda").get<double>());
    expect_near(result.advantages, numbers_of(environment.at("advantages")), kValueTolerance, "advantage");
    expect_near(result.returns, numbers_of(environment.at("returns")), kValueTolerance, "return");
  }
}

TEST(TrainingComparison, PpoUpdates) {
  for (const Json& data : golden().at("ppo_updates")) {
    ActorCritic network = network_from(data.at("parameters"));
    PpoRows rows;
    rows.inputs = numbers_of(data.at("inputs"));
    rows.actions = numbers_of(data.at("actions"));
    rows.log_probabilities = numbers_of(data.at("old_log_probabilities"));
    rows.advantages = numbers_of(data.at("advantages"));
    rows.returns = numbers_of(data.at("returns"));
    std::vector<std::size_t> all_rows(rows.size());
    std::iota(all_rows.begin(), all_rows.end(), std::size_t{0});
    PpoSettings settings;
    ASSERT_EQ(settings.learning_rate, data.at("learning_rate").get<double>());
    PpoUpdater updater(network, settings, kThreads);

    for (const Json& stage : data.at("stages")) {
      const bool is_policy_trained = stage.at("is_policy_trained").get<bool>();
      const std::string what = data.at("name").get<std::string>() + (is_policy_trained ? ", all" : ", value only");
      ActorCriticGradient gradient(network);
      for (int i = 0; i < stage.at("updates").get<int>(); ++i) {
        gradient = updater.update(rows, all_rows, is_policy_trained);
      }
      expect_parameters(network, stage.at("parameters"), kPpoParameterTolerance, what);
      const Json& expected = stage.at("last_gradient");
      expect_near(gradient.value, flat_parameters(expected.at("value"), network.value), kGradientTolerance,
                  what + ", value gradient");
      if (is_policy_trained) {
        expect_near(gradient.policy, flat_parameters(expected.at("policy"), network.policy), kGradientTolerance,
                    what + ", policy gradient");
        expect_near(gradient.log_std, numbers_of(expected.at("log_std")), kGradientTolerance,
                    what + ", log_std gradient");
      }
    }
  }
}

TEST(TrainingComparison, BehaviourCloning) {
  const Json& data = golden().at("behaviour_cloning");
  ActorCritic network = network_from(data.at("parameters"));
  DemonstrationRows rows;
  rows.inputs = numbers_of(data.at("inputs"));
  rows.actions = numbers_of(data.at("actions"));
  BcSettings settings;
  settings.epochs = data.at("epochs").get<std::size_t>();
  settings.learning_rate = data.at("learning_rate").get<double>();
  TrainRandom random(1);  // all rows are in one batch, so their order does not matter

  const BcResult result = clone_behaviour(network.policy, rows, settings, random);

  expect_parameters(network, data.at("trained_parameters"), kBcParameterTolerance, "trained");
  EXPECT_EQ(result.validation_row_count, data.at("validation_rows").get<std::size_t>());
  EXPECT_NEAR(result.validation_loss, data.at("validation_loss").get<double>(), kValueTolerance);
}

}  // namespace
}  // namespace ondos::auto_controller
