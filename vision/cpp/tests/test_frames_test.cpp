// Unit tests of the maze layouts and synthetic camera frames (#298) for what the comparison test does not cover: the
// noise (C++'s random numbers), Python's rounding, errors, and that the frames work as camera frames.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <opencv2/core.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <stdexcept>
#include <vector>

#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/aruco_dictionary.h"
#include "plate_config.h"

namespace ondos::vision::tests {
namespace {

constexpr double kNoiseSigma = 4.0;
constexpr double kStatisticsTolerance = 0.2;

TEST(MazeLayouts, EveryLayoutIsAValidMaze) {
  for (const auto& maze : all_mazes()) {
    EXPECT_TRUE(maze.validate()) << maze.maze_id();
  }
}

TEST(MazeLayouts, Layout6IsTheDemoMazeOfTheRepository) {
  const MazeGrid demo = MazeGrid::load(ONDOS_DEMO_MAZE_FILE);
  EXPECT_EQ(all_mazes().back().to_json().at("walls"), demo.to_json().at("walls"));
}

TEST(MazeLayouts, RoundHalfEvenAsPython) {
  EXPECT_EQ(round_half_even(0.5), 0);
  EXPECT_EQ(round_half_even(1.5), 2);
  EXPECT_EQ(round_half_even(2.5), 2);
  EXPECT_EQ(round_half_even(-0.5), 0);
  EXPECT_EQ(round_half_even(2.6), 3);
}

TEST(MazeLayouts, NoiseFollowsTheSeedAndHasItsSigma) {
  const MazeGrid maze = all_mazes().front();
  SceneOptions noisy;
  noisy.noise_sigma = kNoiseSigma;
  noisy.seed = 7;
  const cv::Mat first = scene(maze, noisy);
  EXPECT_EQ(cv::norm(first, scene(maze, noisy), cv::NORM_INF), 0.0);
  noisy.seed = 8;
  EXPECT_GT(cv::norm(first, scene(maze, noisy), cv::NORM_INF), 0.0);

  // The floor (25) is far from 0 and 255, so the noise is not clipped there: its mean is about -0.5 (the levels are
  // truncated) and its spread about sigma.
  cv::Mat clean_levels;
  scene(maze).convertTo(clean_levels, CV_64F);
  cv::Mat noisy_levels;
  first.convertTo(noisy_levels, CV_64F);
  cv::Scalar mean;
  cv::Scalar spread;
  cv::meanStdDev(noisy_levels - clean_levels, mean, spread);
  EXPECT_NEAR(mean[0], -0.5, kStatisticsTolerance);
  EXPECT_NEAR(spread[0], kNoiseSigma, kNoiseSigma * kStatisticsTolerance);
}

TEST(MazeLayouts, StubCalibratorRefusesAnImageOfAnotherSize) {
  const StubCalibrator calibrator;
  const cv::Mat image = scene(all_mazes().front());
  EXPECT_EQ(calibrator.rectify(image, image_size_px()).data, image.data);
  EXPECT_THROW((void)calibrator.rectify(image, {10, 10}), std::invalid_argument);
  EXPECT_EQ(calibrator.rectified_px_per_mm(image_size_px()), cv::Vec2d(kPxPerMm, kPxPerMm));
}

TEST(CameraFrames, TheFourMarkersAreFoundInAFrame) {
  const auto& config = synthetic_plate_config();
  cv::aruco::DetectorParameters parameters;
  parameters.cornerRefinementMethod = cv::aruco::CORNER_REFINE_SUBPIX;
  const cv::aruco::ArucoDetector detector(aruco_dictionary(config.marker_dictionary), parameters);
  CameraPose pose;
  pose.rotation_deg = 4.0;
  pose.perspective_per_mm = 0.0003;
  std::vector<std::vector<cv::Point2f>> corners;
  std::vector<int> ids;
  detector.detectMarkers(camera_frame(all_mazes().front(), config, pose), corners, ids);
  std::sort(ids.begin(), ids.end());
  EXPECT_EQ(ids, (std::vector<int>{0, 1, 2, 3}));
}

TEST(CameraFrames, NoiseFollowsTheSeed) {
  const auto& config = synthetic_plate_config();
  Lighting lighting;
  lighting.noise_sigma = kNoiseSigma;
  lighting.seed = 3;
  const cv::Mat frame = camera_frame(all_mazes().front(), config, {}, lighting);
  EXPECT_EQ(cv::norm(frame, camera_frame(all_mazes().front(), config, {}, lighting), cv::NORM_INF), 0.0);
}

TEST(CameraFrames, TheHandReachesItsFingertips) {
  const auto polygons = hand_polygons_mm({0.0, 0.0});
  double leftmost_mm = 0.0;
  for (const auto& polygon : polygons) {
    for (const auto& point : polygon) {
      leftmost_mm = std::min(leftmost_mm, point.x_mm);
    }
  }
  EXPECT_DOUBLE_EQ(-leftmost_mm, kHandReachMm);
}

// Every DICT_ name of cv2.aruco in OpenCV 4.14.0, with the marker size (bits) and number of markers of its dictionary
// there: sorted(n for n in dir(cv2.aruco) if n.startswith("DICT_")).
TEST(ArucoDictionary, KnowsTheNamesOfPython) {
  struct Expected {
    const char* name;
    int marker_size;
    int markers;
  };
  const std::vector<Expected> expected{
      {"DICT_4X4_100", 4, 100},          {"DICT_4X4_1000", 4, 1000},        {"DICT_4X4_250", 4, 250},
      {"DICT_4X4_50", 4, 50},            {"DICT_5X5_100", 5, 100},          {"DICT_5X5_1000", 5, 1000},
      {"DICT_5X5_250", 5, 250},          {"DICT_5X5_50", 5, 50},            {"DICT_6X6_100", 6, 100},
      {"DICT_6X6_1000", 6, 1000},        {"DICT_6X6_250", 6, 250},          {"DICT_6X6_50", 6, 50},
      {"DICT_7X7_100", 7, 100},          {"DICT_7X7_1000", 7, 1000},        {"DICT_7X7_250", 7, 250},
      {"DICT_7X7_50", 7, 50},            {"DICT_APRILTAG_16H5", 4, 30},     {"DICT_APRILTAG_16h5", 4, 30},
      {"DICT_APRILTAG_25H9", 5, 35},     {"DICT_APRILTAG_25h9", 5, 35},     {"DICT_APRILTAG_36H10", 6, 2320},
      {"DICT_APRILTAG_36H11", 6, 587},   {"DICT_APRILTAG_36h10", 6, 2320},  {"DICT_APRILTAG_36h11", 6, 587},
      {"DICT_ARUCO_MIP_36H12", 6, 250},  {"DICT_ARUCO_MIP_36h12", 6, 250},  {"DICT_ARUCO_ORIGINAL", 5, 1024},
  };
  for (const auto& item : expected) {
    const cv::aruco::Dictionary dictionary = aruco_dictionary(item.name);
    EXPECT_EQ(dictionary.markerSize, item.marker_size) << item.name;
    EXPECT_EQ(dictionary.bytesList.rows, item.markers) << item.name;
  }
}

TEST(ArucoDictionary, UnknownNameIsRefused) {
  EXPECT_NO_THROW((void)aruco_dictionary("DICT_4X4_50"));
  EXPECT_THROW((void)aruco_dictionary("DICT_4X4_51"), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::vision::tests
