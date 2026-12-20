// Comparison test of EditDetector (#305, CONTRIBUTING, C++ port).
//
// The Python EditDetector ran the steps of golden/edit_detector/python_edit_detector_golden.json (update on a saved
// rectified frame, advance the clock, set_maze, mark_scanned, change a variable) and saved its observation after each
// step and, for each update that compared two frames, the moving and the bright areas (see the README next to it).
// The C++ detector runs the same steps and must give the same.
#include <gtest/gtest.h>

#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "edit_test_frames.h"
#include "ondos/vision/edit_detector.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {
namespace {

// The areas are pixel counts times the area of a pixel, computed in the same order on both sides.
constexpr double kAreaToleranceMm2 = 1e-9;
constexpr double kStartTimeS = 100.0;

std::string golden_path(const std::string& name) {
  return std::string(ONDOS_VISION_GOLDEN_DIR) + "/edit_detector/" + name;
}

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_edit_detector_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

std::vector<MarkerCornersMm> markers_from(const Json& markers) {
  std::vector<MarkerCornersMm> corners;
  for (const auto& marker : markers) {
    MarkerCornersMm square;
    for (std::size_t i = 0; i < square.size(); ++i) {
      square[i] = {marker[i][0], marker[i][1]};
    }
    corners.push_back(square);
  }
  return corners;
}

void expect_same_observation(const EditObservation& actual, const Json& expected, const std::string& where) {
  EXPECT_EQ(std::string(msg::to_string(actual.state)), expected.at("state").get<std::string>()) << where;
  if (expected.at("reason").is_null()) {
    EXPECT_FALSE(actual.reason) << where;
  } else {
    ASSERT_TRUE(actual.reason) << where;
    EXPECT_EQ(std::string(msg::to_string(*actual.reason)), expected.at("reason").get<std::string>()) << where;
  }
  EXPECT_EQ(actual.is_rescan_due, expected.at("is_rescan_due").get<bool>()) << where;
}

void expect_same_areas(const std::optional<EditCheck>& actual, const Json& expected, const std::string& where) {
  if (expected.is_null()) {
    EXPECT_FALSE(actual) << where;
    return;
  }
  ASSERT_TRUE(actual) << where;
  EXPECT_NEAR(actual->motion_mm2, expected[0].get<double>(), kAreaToleranceMm2) << where;
  EXPECT_NEAR(actual->bright_blob_mm2, expected[1].get<double>(), kAreaToleranceMm2) << where;
}

TEST(EditDetectorComparison, SameObservationsAndAreasAsPythonStepByStep) {
  for (const auto& scenario : golden().at("scenarios")) {
    VisionVariables variables;
    double now_s = kStartTimeS;
    EditDetector detector(test_frames::apply_values(variables, scenario.at("settings")),
                          cv::Size2d(scenario.at("plate_size_mm")[0], scenario.at("plate_size_mm")[1]),
                          [&now_s] { return now_s; }, markers_from(scenario.at("marker_corners_mm")));
    int step_number = 0;
    for (const auto& step : scenario.at("steps")) {
      const std::string op = step.at("op");
      const std::string where = scenario.at("name").get<std::string>() + ", step " + std::to_string(step_number++) +
                                " (" + op + (step.contains("frame") ? " " + step.at("frame").get<std::string>() : "") +
                                ")";
      if (op == "update") {
        const cv::Mat frame = cv::imread(golden_path(step.at("frame").get<std::string>() + ".png"),
                                         cv::IMREAD_UNCHANGED);
        ASSERT_FALSE(frame.empty()) << where;
        std::optional<BoardPoint> ball_mm;
        if (!step.at("ball").is_null()) {
          ball_mm = BoardPoint{step.at("ball")[0], step.at("ball")[1]};
        }
        expect_same_observation(detector.update(frame, step.at("markers"), ball_mm), step, where);
        expect_same_areas(detector.last_check(), step.at("areas_mm2"), where);
        continue;
      }
      if (op == "clock") {
        now_s += step.at("advance_s").get<double>();
      } else if (op == "set_maze") {
        detector.set_maze(MazeGrid::load(golden_path(step.at("maze").get<std::string>() + ".json")));
      } else if (op == "mark_scanned") {
        detector.mark_scanned();
      } else if (op == "variables") {
        detector.set_settings(test_frames::apply_values(variables, step.at("values")));
      }
      expect_same_observation(detector.observation(), step, where);
    }
  }
}

}  // namespace
}  // namespace ondos::vision
