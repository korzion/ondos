// The synthetic rectified frames (160 x 120) of the edit tests (#305), as in vision/tests/test_edit_detector.py: black
// floor, white walls, a grey hand. Used by the unit tests of EditDetector, EditStateFlow and EditMonitor.
#pragma once

#include <cmath>
#include <fstream>
#include <gtest/gtest.h>
#include <opencv2/core.hpp>

#include "ondos/board_point.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/edit_detector.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::test_frames {

constexpr int kWidthPx = 160;
constexpr int kHeightPx = 120;
inline const cv::Size2d kPlateSizeMm(200.0, 200.0);
constexpr unsigned char kFloorLevel = 30;
constexpr unsigned char kWallLevel = 240;
constexpr unsigned char kHandLevel = 190;     // skin: the hand of the demo video (median 185)
constexpr unsigned char kDimHandLevel = 150;  // a hand in shade, still above the floor level
constexpr unsigned char kDarkGreyFloorLevel = 90;  // the printed plate's floor under side light
inline const cv::Rect kHand(60, 40, 40, 30);  // about 2500 mm2 on this playfield, far above the 340 mm2 starting value
constexpr double kNoiseSigma = 2.0;
constexpr double kStartTimeS = 100.0;
inline const BoardPoint kMarkerCentreMm{80.0, -80.0};
constexpr double kMarkerSideMm = 18.0;
constexpr double kMarkerBorderMm = 2.5;  // the white border of the printed marker

// The C.7 defaults of shared/interfaces/variables.json.
inline EditSettings default_settings() { return edit_settings_from(VisionVariables()); }

// Applies values ({name: value}, as in the golden data) to variables and returns the edit settings. The golden values
// are in range, so nothing may be refused or limited.
inline EditSettings apply_values(VisionVariables& variables, const Json& values) {
  const VariablesUpdate update = variables.apply(values);
  EXPECT_FALSE(update.is_rejected()) << update.rejection;
  EXPECT_TRUE(update.limited.empty()) << values;
  return edit_settings_from(variables);
}

// Black floor with a few white wall lines (2 px wide); wall_offset_px moves one of them.
inline cv::Mat maze_frame(int wall_offset_px = 0) {
  cv::Mat frame(kHeightPx, kWidthPx, CV_8UC1, cv::Scalar(kFloorLevel));
  frame.colRange(20, 22).setTo(kWallLevel);
  frame.rowRange(40, 42).setTo(kWallLevel);
  frame(cv::Rect(30, 80 + wall_offset_px, 70, 2)).setTo(kWallLevel);
  return frame;
}

inline cv::Mat with_hand(const cv::Mat& frame, unsigned char level = kHandLevel) {
  cv::Mat result = frame.clone();
  result(kHand).setTo(level);
  return result;
}

// (column, row) of a board point in the rectified layout: column 0 = -x edge, row 0 = +y edge.
inline cv::Point pixel_of(BoardPoint point_mm) {
  return {static_cast<int>(std::nearbyint((point_mm.x_mm + kPlateSizeMm.width / 2) * kWidthPx / kPlateSizeMm.width)),
          static_cast<int>(
              std::nearbyint((kPlateSizeMm.height / 2 - point_mm.y_mm) * kHeightPx / kPlateSizeMm.height))};
}

inline cv::Mat with_blob(const cv::Mat& frame, BoardPoint centre_mm, int half_size_px) {
  cv::Mat result = frame.clone();
  const cv::Point centre = pixel_of(centre_mm);
  result(cv::Rect(centre.x - half_size_px, centre.y - half_size_px, 2 * half_size_px, 2 * half_size_px))
      .setTo(kHandLevel);
  return result;
}

inline MarkerCornersMm marker_corners(BoardPoint centre_mm, double side_mm) {
  const double half_mm = side_mm / 2;
  return {BoardPoint{centre_mm.x_mm - half_mm, centre_mm.y_mm + half_mm},
          BoardPoint{centre_mm.x_mm + half_mm, centre_mm.y_mm + half_mm},
          BoardPoint{centre_mm.x_mm + half_mm, centre_mm.y_mm - half_mm},
          BoardPoint{centre_mm.x_mm - half_mm, centre_mm.y_mm - half_mm}};
}

// The marker with its white border, shining like a hand.
inline cv::Mat with_bright_marker(const cv::Mat& frame) {
  cv::Mat result = frame.clone();
  const double half_mm = kMarkerSideMm / 2 + kMarkerBorderMm;
  const cv::Point top_left = pixel_of({kMarkerCentreMm.x_mm - half_mm, kMarkerCentreMm.y_mm + half_mm});
  const cv::Point bottom_right = pixel_of({kMarkerCentreMm.x_mm + half_mm, kMarkerCentreMm.y_mm - half_mm});
  result(cv::Rect(top_left, bottom_right)).setTo(kHandLevel);
  return result;
}

inline Json example_maze_json() {
  std::ifstream input(ONDOS_EXAMPLE_MAZE_FILE);
  return Json::parse(input);
}

inline MazeGrid example_maze(const Json& changes = Json::object()) {
  Json maze = example_maze_json();
  maze.update(changes);
  return MazeGrid::from_json(maze);
}

}  // namespace ondos::vision::test_frames
