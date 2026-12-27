// Comparison test of C++ AIController against Python AIController golden vectors (#312, #313).
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/json.h"

namespace ondos::auto_controller::testing {
namespace {

namespace fs = std::filesystem;

constexpr double kActionTolerance = 1e-5;
constexpr std::size_t kExpectedGoldenCases = 109;

Observation observation_from_json(const Json& obs_json) {
  Observation obs;
  obs.vx_mm_s = obs_json.at("vx_mm_s").get<float>();
  obs.vy_mm_s = obs_json.at("vy_mm_s").get<float>();
  obs.tilt_x_deg = obs_json.at("tilt_x_deg").get<float>();
  obs.tilt_y_deg = obs_json.at("tilt_y_deg").get<float>();
  obs.target_tilt_x_deg = obs_json.at("target_tilt_x_deg").get<float>();
  obs.target_tilt_y_deg = obs_json.at("target_tilt_y_deg").get<float>();
  const Json& pts = obs_json.at("target_points_mm");
  for (std::size_t i = 0; i < kRoutePointCount; ++i) {
    obs.target_points_mm[i] = {pts.at(i).at(0).get<float>(), pts.at(i).at(1).get<float>()};
  }
  return obs;
}

void verify_model_against_golden(const std::string& version, msg::Policy expected_policy) {
  AIController controller(fs::path(ONDOS_MODELS_DIR));
  controller.load(version);
  EXPECT_EQ(controller.model_version(), std::optional<std::string>(version));
  EXPECT_EQ(controller.policy(), std::optional<msg::Policy>(expected_policy));

  std::ifstream input(fs::path(ONDOS_MLP_GOLDEN_DIR) / (version + "_golden.json"), std::ios::binary);
  ASSERT_TRUE(input.good());
  const Json golden = Json::parse(input);
  ASSERT_EQ(golden.at("model_version").get<std::string>(), version);

  const Json& cases = golden.at("cases");
  ASSERT_EQ(cases.size(), kExpectedGoldenCases);

  bool saw_clipped = false;
  bool saw_unclipped = false;
  for (const Json& entry : cases) {
    SCOPED_TRACE(entry.at("name").get<std::string>());
    const Observation obs = observation_from_json(entry.at("observation"));
    const NormalizedAction got = controller.act(obs);
    const double exp_x = entry.at("action").at(0).get<double>();
    const double exp_y = entry.at("action").at(1).get<double>();
    EXPECT_NEAR(got.x, exp_x, kActionTolerance);
    EXPECT_NEAR(got.y, exp_y, kActionTolerance);
    EXPECT_GE(got.x, -1.0);
    EXPECT_LE(got.x, 1.0);
    EXPECT_GE(got.y, -1.0);
    EXPECT_LE(got.y, 1.0);

    saw_clipped = saw_clipped || (std::abs(exp_x) == 1.0) || (std::abs(exp_y) == 1.0);
    saw_unclipped = saw_unclipped || (std::abs(exp_x) < 1.0 && std::abs(exp_y) < 1.0);
  }
  EXPECT_TRUE(saw_clipped);
  EXPECT_TRUE(saw_unclipped);
}

TEST(AIControllerComparison, DefaultLoadSelectsNewestCommittedModel) {
  const std::optional<std::string> expected = newest_model_version(fs::path(ONDOS_MODELS_DIR));
  ASSERT_TRUE(expected.has_value());
  AIController controller(fs::path(ONDOS_MODELS_DIR));
  controller.load();
  EXPECT_EQ(controller.model_version(), expected);
  EXPECT_EQ(controller.policy(), std::optional<msg::Policy>(policy_of(*expected)));
}

TEST(AIControllerComparison, BcModelMatchesPythonGoldenVectors) {
  verify_model_against_golden("bc-20261201-1", msg::Policy::kImitation);
}

TEST(AIControllerComparison, PpoModelMatchesPythonGoldenVectors) {
  verify_model_against_golden("ppo-20261201-2", msg::Policy::kRl);
}

TEST(AIControllerComparison, ModelsTrainedInCppMatchPyTorchGoldenVectors) {
  verify_model_against_golden("ppo-20261223-4", msg::Policy::kRl);
  verify_model_against_golden("ppo-20261227-2", msg::Policy::kRl);
}

}  // namespace
}  // namespace ondos::auto_controller::testing
