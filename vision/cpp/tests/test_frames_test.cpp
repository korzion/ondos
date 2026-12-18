// Unit tests of the maze layouts and synthetic camera frames (#298) for what the comparison test does not cover: the
// noise (C++'s random numbers), Python's rounding, errors, and that the frames work as camera frames.
#include <gtest/gtest.h>

#include <cmath>
#include <opencv2/core.hpp>
#include <opencv2/objdetect/aruco_detector.hpp>
#include <stdexcept>
#include <vector>

#include "aruco_dictionary.h"
#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/maze_grid.h"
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
  cv::Mat difference;
  scene(maze).convertTo(difference, CV_64F);
  cv::Mat noisy_levels;
  first.convertTo(noisy_levels, CV_64F);
  cv::Scalar mean;
  cv::Scalar spread;
  cv::meanStdDev(noisy_levels - difference, mean, spread);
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

TEST(ArucoDictionary, UnknownNameIsRefused) {
  EXPECT_NO_THROW((void)aruco_dictionary("DICT_4X4_50"));
  EXPECT_THROW((void)aruco_dictionary("DICT_4X4_51"), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::vision::tests
