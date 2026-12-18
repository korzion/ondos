// Unit tests for C++ AIController (model loading, validation, forward pass, clamping, and error handling).
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <limits>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/json.h"

namespace ondos::auto_controller::testing {
namespace {

namespace fs = std::filesystem;

constexpr double kActionTolerance = 1e-9;
constexpr double kDecisionBudgetMs = 5.0;  // D-R3
constexpr std::size_t kTimingSamples = 1000;
constexpr std::size_t kNetworkInputDim = 12;

std::vector<std::string> canonical_input_keys() {
  return {
      "target_points_mm",
      "target_tilt_x_deg",
      "target_tilt_y_deg",
      "tilt_x_deg",
      "tilt_y_deg",
      "vx_mm_s",
      "vy_mm_s",
  };
}

class AIControllerFiles : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    dir_ = fs::temp_directory_path() /
           (std::string("ondos_ai_") + std::to_string(std::random_device{}()) + "_" +
            info->test_suite_name() + "_" + info->name());
    fs::remove_all(dir_);
    fs::create_directories(dir_);
  }

  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(dir_, ignored);
  }

  void write_text(const fs::path& path, const std::string& content) const {
    std::ofstream(path, std::ios::binary) << content;
  }

  void write_metadata(const std::string& version, const Json& override_fields = Json::object()) const {
    const std::string expected_policy(msg::to_string(policy_of(version)));
    Json meta = {
        {"model_version", version},
        {"policy", expected_policy},
        {"observation_scales",
         {{"velocity_mm_s", 500.0}, {"tilt_deg", 15.0}, {"target_offset_mm", 100.0}}},
    };
    if (override_fields.is_object()) {
      for (const auto& [k, v] : override_fields.items()) {
        meta[k] = v;
      }
    }
    write_text(metadata_file(dir_, version), meta.dump(2));
  }

  void write_simple_weights(const std::string& version, double bias_x = 0.25, double bias_y = -0.4,
                            double weight_vx_to_x = 0.5, double weight_vy_to_y = -0.5,
                            const Json& override_fields = Json::object()) const {
    // Pass-through first hidden layer size 2 (tanh), then 2-output linear layer.
    Json row0(kNetworkInputDim, 0.0);
    Json row1(kNetworkInputDim, 0.0);
    row0[10] = weight_vx_to_x;  // index 10 is vx_mm_s in alphabetical input_keys order
    row1[11] = weight_vy_to_y;  // index 11 is vy_mm_s
    Json weights = {
        {"model_version", version},
        {"input_keys", canonical_input_keys()},
        {"output_min", -1.0},
        {"output_max", 1.0},
        {"layers",
         Json::array({
             {
                 {"activation", "tanh"},
                 {"biases", Json::array({0.0, 0.0})},
                 {"weights", Json::array({row0, row1})},
             },
             {
                 {"activation", "none"},
                 {"biases", Json::array({bias_x, bias_y})},
                 {"weights", Json::array({Json::array({1.0, 0.0}), Json::array({0.0, 1.0})})},
             },
         })},
    };
    if (override_fields.is_object()) {
      for (const auto& [k, v] : override_fields.items()) {
        weights[k] = v;
      }
    }
    write_text(weights_file(dir_, version), weights.dump(2));
  }

  void write_complete_model(const std::string& version) const {
    write_metadata(version);
    write_simple_weights(version);
  }

  fs::path dir_;
};

TEST_F(AIControllerFiles, ModelVersionValidationAndPolicyMapping) {
  EXPECT_TRUE(is_model_version("ppo-20261201-1"));
  EXPECT_TRUE(is_model_version("bc-20261201-12"));
  EXPECT_FALSE(is_model_version("latest"));
  EXPECT_FALSE(is_model_version("rl-20261201-1"));
  EXPECT_FALSE(is_model_version("ppo-2026121-1"));
  EXPECT_FALSE(is_model_version("ppo-20261201-"));
  EXPECT_FALSE(is_model_version("ppo-20261201-abc"));

  EXPECT_EQ(policy_of("ppo-20261201-2"), msg::Policy::kRl);
  EXPECT_EQ(policy_of("bc-20261201-1"), msg::Policy::kImitation);
  EXPECT_THROW(static_cast<void>(policy_of("bad-version")), std::invalid_argument);
}

TEST_F(AIControllerFiles, ListAndNewestModelVersionSortsChronologicallyAndIgnoresIncomplete) {
  EXPECT_TRUE(list_model_versions(dir_ / "missing").empty());
  EXPECT_FALSE(newest_model_version(dir_).has_value());

  write_complete_model("bc-20261201-1");
  write_complete_model("ppo-20261201-10");
  write_complete_model("ppo-20261201-2");
  write_complete_model("ppo-20261130-9");
  // Incomplete pairs (only weights or only metadata) and unrelated filenames are ignored.
  write_simple_weights("ppo-20261205-1");
  write_metadata("ppo-20261205-2");
  write_text(dir_ / "notes.weights.json", "{}");

  const std::vector<std::string> expected = {
      "ppo-20261130-9",
      "bc-20261201-1",
      "ppo-20261201-2",
      "ppo-20261201-10",
  };
  EXPECT_EQ(list_model_versions(dir_), expected);
  EXPECT_EQ(newest_model_version(dir_), std::optional<std::string>("ppo-20261201-10"));
}

TEST_F(AIControllerFiles, LoadSetsVersionPolicyAndObservationScales) {
  write_metadata("bc-20261130-3",
                 {{"observation_scales",
                   {{"velocity_mm_s", 250.0}, {"tilt_deg", 15.0}, {"target_offset_mm", 100.0}}}});
  write_simple_weights("bc-20261130-3");

  AIController controller(dir_);
  EXPECT_FALSE(controller.is_loaded());
  EXPECT_FALSE(controller.model_version().has_value());
  EXPECT_FALSE(controller.policy().has_value());

  controller.load("bc-20261130-3");
  EXPECT_TRUE(controller.is_loaded());
  EXPECT_EQ(controller.model_version(), std::optional<std::string>("bc-20261130-3"));
  EXPECT_EQ(controller.policy(), std::optional<msg::Policy>(msg::Policy::kImitation));
  EXPECT_DOUBLE_EQ(controller.observation_builder().scales().velocity_mm_s, 250.0);
}

TEST_F(AIControllerFiles, LoadWithoutVersionSelectsNewestModel) {
  write_complete_model("ppo-20261201-1");
  write_complete_model("ppo-20261202-1");

  AIController controller(dir_);
  controller.load();
  EXPECT_EQ(controller.model_version(), std::optional<std::string>("ppo-20261202-1"));
  EXPECT_EQ(controller.policy(), std::optional<msg::Policy>(msg::Policy::kRl));
}

TEST_F(AIControllerFiles, ActGivesDeterministicActionWithinLimits) {
  write_metadata("ppo-20261201-1");
  write_simple_weights("ppo-20261201-1", /*bias_x=*/0.8, /*bias_y=*/-0.9, /*weight_vx_to_x=*/1.0,
                       /*weight_vy_to_y=*/1.0);

  AIController controller(dir_);
  controller.load("ppo-20261201-1");

  Observation obs;
  obs.vx_mm_s = 0.0F;
  obs.vy_mm_s = 0.0F;
  const NormalizedAction a1 = controller.act(obs);
  const NormalizedAction a2 = controller.act(obs);
  EXPECT_NEAR(a1.x, 0.8, kActionTolerance);
  EXPECT_NEAR(a1.y, -0.9, kActionTolerance);
  EXPECT_DOUBLE_EQ(a1.x, a2.x);
  EXPECT_DOUBLE_EQ(a1.y, a2.y);

  // Outputs past [-1, 1] are clamped to [-1, 1].
  obs.vx_mm_s = 2.0F;
  obs.vy_mm_s = -2.0F;
  const NormalizedAction clipped = controller.act(obs);
  EXPECT_DOUBLE_EQ(clipped.x, 1.0);
  EXPECT_DOUBLE_EQ(clipped.y, -1.0);
}

TEST_F(AIControllerFiles, ActAndObservationBuilderBeforeLoadThrowNoModelError) {
  const AIController controller(dir_);
  EXPECT_THROW(static_cast<void>(controller.act(Observation{})), NoModelError);
  EXPECT_THROW(static_cast<void>(controller.observation_builder()), NoModelError);
}

TEST_F(AIControllerFiles, MissingOrInvalidVersionThrowsModelLoadError) {
  AIController controller(dir_);
  EXPECT_THROW(controller.load(), ModelLoadError);
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);
  EXPECT_THROW(controller.load("latest"), ModelLoadError);
}

TEST_F(AIControllerFiles, InvalidMetadataThrowsModelLoadError) {
  AIController controller(dir_);

  // Mismatched model_version inside JSON
  write_complete_model("ppo-20261201-1");
  write_metadata("ppo-20261201-1", {{"model_version", "ppo-20261201-2"}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Mismatched policy
  write_metadata("ppo-20261201-1", {{"policy", "imitation"}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Unknown field
  write_metadata("ppo-20261201-1", {{"extra", 1}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Non-positive observation scale
  write_metadata("ppo-20261201-1",
                 {{"observation_scales",
                   {{"velocity_mm_s", 0.0}, {"tilt_deg", 15.0}, {"target_offset_mm", 100.0}}}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Corrupt JSON
  write_text(metadata_file(dir_, "ppo-20261201-1"), "{broken");
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Number overflow (Json::out_of_range) must become ModelLoadError, not crash.
  write_text(metadata_file(dir_, "ppo-20261201-1"),
             "{\"model_version\": \"ppo-20261201-1\", \"policy\": \"rl\", "
             "\"observation_scales\": {\"velocity_mm_s\": 1e999, \"tilt_deg\": 15.0, \"target_offset_mm\": 100.0}}");
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);
}

TEST_F(AIControllerFiles, InvalidWeightsThrowsModelLoadError) {
  AIController controller(dir_);

  // Unsupported activation (e.g. relu)
  write_complete_model("ppo-20261201-1");
  Json bad_act = Json::parse(std::ifstream(weights_file(dir_, "ppo-20261201-1")));
  bad_act["layers"][0]["activation"] = "relu";
  write_text(weights_file(dir_, "ppo-20261201-1"), bad_act.dump());
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Output bounds other than [-1, 1]
  write_complete_model("ppo-20261201-1");
  write_simple_weights("ppo-20261201-1", 0.0, 0.0, 0.0, 0.0, {{"output_max", 2.0}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Wrong input_keys count
  write_complete_model("ppo-20261201-1");
  write_simple_weights("ppo-20261201-1", 0.0, 0.0, 0.0, 0.0, {{"input_keys", Json::array({"vx_mm_s"})}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Wrong final output dimension (3 instead of 2)
  write_complete_model("ppo-20261201-1");
  const Json zero_row(kNetworkInputDim, 0.0);
  write_simple_weights(
      "ppo-20261201-1", 0.0, 0.0, 0.0, 0.0,
      {{"layers",
        Json::array({{
            {"activation", "none"},
            {"biases", Json::array({0.0, 0.0, 0.0})},
            {"weights", Json::array({zero_row, zero_row, zero_row})},
        }})}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Mismatched inner layer dimensions
  write_complete_model("ppo-20261201-1");
  Json bad_dims = Json::parse(std::ifstream(weights_file(dir_, "ppo-20261201-1")));
  bad_dims["layers"][1]["weights"][0] = Json::array({1.0});
  write_text(weights_file(dir_, "ppo-20261201-1"), bad_dims.dump());
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Non-number (bool) weight
  write_complete_model("ppo-20261201-1");
  Json bool_weight = Json::parse(std::ifstream(weights_file(dir_, "ppo-20261201-1")));
  bool_weight["layers"][1]["weights"][0][0] = true;
  write_text(weights_file(dir_, "ppo-20261201-1"), bool_weight.dump());
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Empty layers
  write_complete_model("ppo-20261201-1");
  write_simple_weights("ppo-20261201-1", 0.0, 0.0, 0.0, 0.0, {{"layers", Json::array()}});
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Truncated / broken weights JSON
  write_text(weights_file(dir_, "ppo-20261201-1"), "{not json");
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);

  // Number overflow (Json::out_of_range) in weights file must become ModelLoadError.
  write_complete_model("ppo-20261201-1");
  write_text(weights_file(dir_, "ppo-20261201-1"),
             "{\"model_version\": \"ppo-20261201-1\", \"input_keys\": "
             "[\"target_points_mm\",\"target_tilt_x_deg\",\"target_tilt_y_deg\","
             "\"tilt_x_deg\",\"tilt_y_deg\",\"vx_mm_s\",\"vy_mm_s\"], "
             "\"output_min\": -1.0, \"output_max\": 1.0, "
             "\"layers\": [{\"activation\": \"none\", \"biases\": [1e999, 0.0], \"weights\": []}]}");
  EXPECT_THROW(controller.load("ppo-20261201-1"), ModelLoadError);
}

TEST_F(AIControllerFiles, FailedLoadKeepsPreviouslyLoadedModel) {
  write_complete_model("ppo-20261201-1");
  AIController controller(dir_);
  controller.load("ppo-20261201-1");

  EXPECT_THROW(controller.load("ppo-20991231-1"), ModelLoadError);
  EXPECT_EQ(controller.model_version(), std::optional<std::string>("ppo-20261201-1"));
  EXPECT_NO_THROW(static_cast<void>(controller.act(Observation{})));
}

TEST_F(AIControllerFiles, NonFiniteObservationThrowsInvalidActionError) {
  write_complete_model("ppo-20261201-1");
  AIController controller(dir_);
  controller.load("ppo-20261201-1");

  Observation obs;
  obs.vx_mm_s = std::numeric_limits<float>::quiet_NaN();
  EXPECT_THROW(static_cast<void>(controller.act(obs)), InvalidActionError);

  obs.vx_mm_s = std::numeric_limits<float>::infinity();
  EXPECT_THROW(static_cast<void>(controller.act(obs)), InvalidActionError);
}

TEST(AIControllerPerformance, DecisionTimeIsFarBelowBudget) {
  AIController controller(fs::path(ONDOS_MODELS_DIR));
  controller.load("ppo-20261201-2");

  msg::VisionBall ball;
  ball.vx_mm_s = 30.0;
  ball.vy_mm_s = -10.0;
  msg::PlatformState tilt;
  tilt.tilt_x_deg = 1.0;
  tilt.tilt_y_deg = 0.5;
  const Observation obs =
      controller.observation_builder().build(ball, tilt, {0.0, 0.0}, {BoardPoint{40.0, 0.0}, BoardPoint{40.0, 40.0}});

  std::vector<double> durations_ms;
  durations_ms.reserve(kTimingSamples);
  for (std::size_t i = 0; i < kTimingSamples; ++i) {
    const auto t0 = std::chrono::steady_clock::now();
    const NormalizedAction action = controller.act(obs);
    const auto t1 = std::chrono::steady_clock::now();
    EXPECT_TRUE(std::isfinite(action.x) && std::isfinite(action.y));
    durations_ms.push_back(std::chrono::duration<double, std::milli>(t1 - t0).count());
  }
  std::sort(durations_ms.begin(), durations_ms.end());
  const std::size_t p99_index = (durations_ms.size() * 99) / 100;
  EXPECT_LT(durations_ms[p99_index], kDecisionBudgetMs);
}

}  // namespace
}  // namespace ondos::auto_controller::testing
