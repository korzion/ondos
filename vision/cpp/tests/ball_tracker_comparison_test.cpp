// Comparison test of BallTracker (#303, CONTRIBUTING, C++ port).
//
// The Python BallTracker ran the scenarios of golden/ball_tracker/python_ball_tracker_golden.json: for each a new
// tracker with its variables and calibrator, then steps on saved frames, and saved the ball state of every frame (see
// the README next to it). The C++ tracker runs the same steps on the same frames and must give the same states.
#include <gtest/gtest.h>

#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/ball_tracker.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::tests {
namespace {

// Both sides run OpenCV 4.14.0 on the same frames and find the same blob, pixel for pixel. The pixel -> board mapping
// differs in the last bits between builds (board_calibrator_comparison_test.cpp), so the positions differ by up to
// about 1e-5 mm and the speeds by up to about 2e-4 mm/s. The position tolerance is the calibrator's; a speed is a
// position difference over one frame, so its tolerance is the same difference at 30 frames per second.
constexpr double kPositionToleranceMm = 1e-3;
constexpr double kFramesPerSecond = 30.0;
constexpr double kSpeedToleranceMmS = kFramesPerSecond * kPositionToleranceMm;

std::string golden_path(const std::string& name) {
  return std::string(ONDOS_VISION_GOLDEN_DIR) + "/ball_tracker/" + name;
}

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_ball_tracker_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

cv::Mat frame_named(const std::string& name) {
  const cv::Mat frame = cv::imread(golden_path(name + ".png"), cv::IMREAD_COLOR);
  EXPECT_FALSE(frame.empty()) << name;
  return frame;
}

BoardCalibrator calibrator_of(const Json& plate) {
  std::vector<MarkerConfig> markers;
  for (const auto& marker : plate.at("markers")) {
    markers.push_back({marker.at("id").get<int>(), marker.at("centre_x_mm").get<double>(),
                       marker.at("centre_y_mm").get<double>()});
  }
  const cv::Size2d plate_size_mm(plate.at("plate_width_mm").get<double>(), plate.at("plate_height_mm").get<double>());
  return BoardCalibrator(plate.at("marker_dictionary").get<std::string>(), plate.at("marker_size_mm").get<double>(),
                         markers, plate_size_mm);
}

// The golden values are in range, so nothing may be refused or limited.
void apply_values(VisionVariables& variables, const Json& values, const std::string& where) {
  const VariablesUpdate update = variables.apply(values);
  EXPECT_FALSE(update.is_rejected()) << where << ": " << update.rejection;
  EXPECT_TRUE(update.limited.empty()) << where;
}

void expect_same_measurement(const std::optional<double>& actual, const Json& expected, const std::string& where) {
  if (expected.is_null()) {
    EXPECT_FALSE(actual) << where;
    return;
  }
  ASSERT_TRUE(actual) << where;
  EXPECT_NEAR(*actual, expected.get<double>(), kPositionToleranceMm) << where;
}

void expect_same_state(const BallState& state, const Json& expected, const std::string& where) {
  EXPECT_NEAR(state.x_mm, expected.at("x_mm").get<double>(), kPositionToleranceMm) << where;
  EXPECT_NEAR(state.y_mm, expected.at("y_mm").get<double>(), kPositionToleranceMm) << where;
  EXPECT_NEAR(state.vx_mm_s, expected.at("vx_mm_s").get<double>(), kSpeedToleranceMmS) << where;
  EXPECT_NEAR(state.vy_mm_s, expected.at("vy_mm_s").get<double>(), kSpeedToleranceMmS) << where;
  EXPECT_EQ(state.is_visible, expected.at("is_visible").get<bool>()) << where;
  EXPECT_EQ(state.is_predicted, expected.at("is_predicted").get<bool>()) << where;
  expect_same_measurement(state.meas_x_mm, expected.at("meas_x_mm"), where + " meas_x_mm");
  expect_same_measurement(state.meas_y_mm, expected.at("meas_y_mm"), where + " meas_y_mm");
}

TEST(BallTrackerComparison, SameStatesAsPythonStepByStep) {
  ASSERT_FALSE(golden().at("scenarios").empty());
  for (const auto& scenario : golden().at("scenarios")) {
    const std::string name = scenario.at("name").get<std::string>();
    VisionVariables variables;
    apply_values(variables, scenario.at("variables"), name);
    BoardCalibrator calibrator = calibrator_of(golden().at("plates").at(scenario.at("plate").get<std::string>()));
    BallTracker tracker(variables, calibrator);
    int step_number = 0;
    for (const auto& step : scenario.at("steps")) {
      const std::string op = step.at("op").get<std::string>();
      const std::string where = name + ", step " + std::to_string(step_number++) + " (" + op + ")";
      if (op == "apply") {
        apply_values(variables, step.at("values"), where);
      } else if (op == "set_ball_diameter_mm") {
        tracker.set_ball_diameter_mm(step.at("diameter_mm").get<double>());
      } else if (op == "calibrate") {
        calibrator.calibrate(frame_named(step.at("frame").get<std::string>()));
      } else if (op == "update") {
        const cv::Mat frame = frame_named(step.at("frame").get<std::string>());
        if (step.value("calibrator_update", true)) {
          calibrator.update(frame);
        }
        expect_same_state(tracker.update(frame, step.at("t_s").get<double>()), step.at("state"), where);
      } else {
        ADD_FAILURE() << where << ": not a step of this test";
      }
    }
  }
}

}  // namespace
}  // namespace ondos::vision::tests
