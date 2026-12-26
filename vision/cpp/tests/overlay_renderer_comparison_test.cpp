// Comparison of OverlayRenderer (#306) with the Python OverlayRenderer: the same frame, ball, maze and extras give the
// same image. tests/golden/overlay_renderer/README.md says how the golden data was made.
#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <string>
#include <vector>

#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/overlay_renderer.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::tests {
namespace {

constexpr std::size_t kCaseCount = 7;  // the README's, so a golden file that was cut short cannot pass
constexpr double kLevelTolerance = 1.0;  // rounding of the resize and of the synthetic frame, in grey levels
constexpr double kNowS = 100.0;
constexpr int kGreyFrameLevel = 128;
constexpr int kCoverHalfSizePx = 40;
constexpr int kCoverLevel = 90;

std::string golden_path(const std::string& name) {
  return std::string(ONDOS_VISION_GOLDEN_DIR) + "/overlay_renderer/" + name;
}

const VisionConfig& config() {
  static const VisionConfig synthetic = load_vision_config(ONDOS_SYNTHETIC_PLATE_CONFIG);
  return synthetic;
}

std::optional<MazeGrid> maze_named(const Json& maze_id) {
  for (const MazeGrid& maze : all_mazes()) {
    if (maze_id == Json(maze.maze_id())) {
      return maze;
    }
  }
  return std::nullopt;
}

cv::Mat frame_of(const Json& golden_case, const CameraPose& pose) {
  const std::string kind = golden_case.at("frame").get<std::string>();
  if (kind == "grey") {
    return cv::Mat(config().frame_height_px, config().frame_width_px, CV_8UC3, cv::Scalar::all(kGreyFrameLevel));
  }
  const std::optional<MazeGrid> maze = maze_named(golden_case.at("maze"));
  cv::Mat frame = camera_frame(maze ? *maze : all_mazes().front(), config(), pose);
  if (kind == "plate-grey") {
    cv::cvtColor(frame, frame, cv::COLOR_BGR2GRAY);
  }
  const int scale = golden_case.at("frame_scale").get<int>();
  if (scale != 1) {
    cv::resize(frame, frame, cv::Size(), scale, scale, cv::INTER_NEAREST);
  }
  return frame;
}

BallState ball_of(const Json& fields) {
  BallState ball;
  ball.x_mm = fields.at("x_mm").get<double>();
  ball.y_mm = fields.at("y_mm").get<double>();
  ball.is_visible = fields.at("is_visible").get<bool>();
  ball.is_predicted = fields.at("is_predicted").get<bool>();
  const Json measured_mm = fields.at("meas_mm");
  if (!measured_mm.is_null()) {
    ball.meas_x_mm = measured_mm[0].get<double>();
    ball.meas_y_mm = measured_mm[1].get<double>();
  }
  return ball;
}

// [row, col, side]
DifferingWall wall_of(const Json& fields) {
  DifferingWall wall{{fields[0].get<int>(), fields[1].get<int>()}, msg::WallSide::kN};
  EXPECT_TRUE(msg::from_string(fields[2].get<std::string>(), wall.side));
  return wall;
}

OverlayExtras extras_of(const Json& golden_case) {
  OverlayExtras extras;
  for (const Json& point : golden_case.at("route_points_mm")) {
    extras.route_points_mm.push_back({point[0].get<double>(), point[1].get<double>()});
  }
  if (!golden_case.at("distance_steps").is_null()) {
    extras.distance_steps = golden_case.at("distance_steps").get<DistanceMap>();
  }
  extras.is_on_exit = golden_case.at("is_on_exit").get<bool>();
  for (const Json& wall : golden_case.at("differing_walls")) {
    extras.differing_walls.push_back(wall_of(wall));
  }
  if (!golden_case.at("scan_failure_reason").is_null()) {
    msg::EditReason reason{};
    EXPECT_TRUE(msg::from_string(golden_case.at("scan_failure_reason").get<std::string>(), reason));
    extras.scan_failure_reason = reason;
  }
  return extras;
}

std::vector<msg::VisionEvent> wall_hits_of(const Json& golden_case) {
  std::vector<msg::VisionEvent> hits;
  for (const Json& fields : golden_case.at("wall_hits")) {
    const DifferingWall wall = wall_of(fields);
    msg::VisionEvent hit;
    hit.cell = wall.cell;
    hit.wall_side = wall.side;
    hits.push_back(hit);
  }
  return hits;
}

cv::Mat drawn_image(const Json& golden_case, const CameraPose& pose) {
  cv::Mat frame = frame_of(golden_case, pose);
  BoardCalibrator calibrator(config());
  calibrator.update(frame);
  if (golden_case.at("is_calibrate_run").get<bool>()) {
    calibrator.calibrate(frame);
  }
  if (golden_case.contains("covered_centre_px")) {  // one marker covered in this frame; the last homography is kept
    const cv::Point centre(golden_case.at("covered_centre_px")[0].get<int>(),
                           golden_case.at("covered_centre_px")[1].get<int>());
    const cv::Point half_size(kCoverHalfSizePx, kCoverHalfSizePx);
    cv::rectangle(frame, centre - half_size, centre + half_size, cv::Scalar::all(kCoverLevel), cv::FILLED);
    calibrator.update(frame);
  }
  const VisionVariables variables;
  OverlayRenderer renderer(calibrator, variables, [] { return kNowS; });
  renderer.show_wall_hits(wall_hits_of(golden_case));
  return renderer.draw(frame, ball_of(golden_case.at("ball")), maze_named(golden_case.at("maze")),
                       extras_of(golden_case));
}

// The pixels where a channel differs by more than the tolerance.
int differing_pixels(const cv::Mat& actual, const cv::Mat& expected) {
  cv::Mat difference;
  cv::absdiff(actual, expected, difference);
  cv::Mat is_same;
  cv::inRange(difference, cv::Scalar::all(0.0), cv::Scalar::all(kLevelTolerance), is_same);
  return static_cast<int>(is_same.total()) - cv::countNonZero(is_same);
}

TEST(OverlayRendererComparison, TheImagesAreThoseOfPython) {
  std::ifstream input(golden_path("python_overlay_renderer_golden.json"));
  const Json golden = Json::parse(input);
  const Json& pose_fields = golden.at("pose");
  CameraPose pose;
  pose.shift_x_px = pose_fields.at("shift_x_px").get<double>();
  pose.shift_y_px = pose_fields.at("shift_y_px").get<double>();
  pose.rotation_deg = pose_fields.at("rotation_deg").get<double>();
  pose.perspective_per_mm = pose_fields.at("perspective_per_mm").get<double>();
  pose.px_per_mm = pose_fields.at("px_per_mm").get<double>();
  ASSERT_EQ(golden.at("cases").size(), kCaseCount);
  for (const Json& golden_case : golden.at("cases")) {
    const std::string name = golden_case.at("name").get<std::string>();
    const cv::Mat expected = cv::imread(golden_path(name + ".png"), cv::IMREAD_COLOR);
    const cv::Mat actual = drawn_image(golden_case, pose);
    ASSERT_EQ(actual.size(), expected.size()) << name;
    ASSERT_EQ(actual.type(), expected.type()) << name;
    EXPECT_EQ(differing_pixels(actual, expected), 0) << name;
  }
}

}  // namespace
}  // namespace ondos::vision::tests
