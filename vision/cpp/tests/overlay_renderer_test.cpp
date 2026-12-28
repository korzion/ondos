// Unit tests of OverlayRenderer (#306) on synthetic camera frames of maze-1, as vision/tests/test_overlay_renderer.py:
// the colours of the overlay are looked up where the known camera pose puts a board position.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <optional>
#include <stdexcept>
#include <vector>

#include "camera_frames.h"
#include "maze_layouts.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/overlay_renderer.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::tests {
namespace {

constexpr int kColourTolerance = 40;  // anti-aliased lines: the centre pixel of a 2 px line is close to the colour
constexpr int kGrey = 128;
constexpr int kBottomTextRows = 40;
const BoardPoint kBallMm{-37.5, 12.5};

const VisionConfig& config() {
  static const VisionConfig synthetic = load_vision_config(ONDOS_SYNTHETIC_PLATE_CONFIG);
  return synthetic;
}

const MazeGrid& maze_1() {
  static const MazeGrid maze = all_mazes().front();
  return maze;
}

const cv::Mat& plate_frame() {
  static const cv::Mat frame = camera_frame(maze_1(), config());
  return frame;
}

cv::Mat grey_frame() { return cv::Mat(plate_frame().size(), CV_8UC3, cv::Scalar::all(kGrey)); }

BallState ball_at(BoardPoint point_mm) {
  BallState ball;
  ball.x_mm = point_mm.x_mm;
  ball.y_mm = point_mm.y_mm;
  ball.is_visible = true;
  ball.meas_x_mm = point_mm.x_mm;
  ball.meas_y_mm = point_mm.y_mm;
  return ball;
}

// A renderer whose calibrator has seen the markers of the frame, with a clock the test sets.
struct Overlay {
  explicit Overlay(const cv::Mat& frame = plate_frame()) { calibrator.update(frame); }

  cv::Mat draw(const OverlayExtras& extras = {}) {
    return renderer.draw(plate_frame(), ball_at(kBallMm), maze_1(), extras);
  }

  double now_s = 100.0;
  VisionVariables variables;
  BoardCalibrator calibrator{config()};
  OverlayRenderer renderer{calibrator, variables, [this] { return now_s; }};
};

::testing::AssertionResult has_colour(const cv::Mat& image, BoardPoint point_mm, const cv::Scalar& bgr) {
  const cv::Vec3d pixel = board_to_pixel_matrix(config(), CameraPose{}) * cv::Vec3d(point_mm.x_mm, point_mm.y_mm, 1.0);
  const auto colour = image.at<cv::Vec3b>(static_cast<int>(std::nearbyint(pixel[1] / pixel[2])),
                                          static_cast<int>(std::nearbyint(pixel[0] / pixel[2])));
  for (int channel = 0; channel < 3; ++channel) {
    if (std::abs(colour[channel] - bgr[channel]) > kColourTolerance) {
      return ::testing::AssertionFailure() << "the pixel is " << colour << ", not " << bgr;
    }
  }
  return ::testing::AssertionSuccess();
}

// The first inner wall on the E side of a cell.
Cell cell_with_an_east_wall() {
  for (int row = 0; row < maze_1().rows(); ++row) {
    for (int col = 0; col + 1 < maze_1().cols(); ++col) {
      if ((maze_1().walls({row, col}) & kWallEast) != 0) {
        return {row, col};
      }
    }
  }
  throw std::logic_error("maze-1 has no inner E wall");
}

BoardPoint middle_of_the_east_side(Cell cell) {
  const BoardPoint centre = maze_1().cell_centre_mm(cell);
  return {centre.x_mm + maze_1().cell_size_mm() / 2.0, centre.y_mm};
}

bool is_same_image(const cv::Mat& a, const cv::Mat& b) { return cv::norm(a, b, cv::NORM_INF) == 0.0; }

TEST(OverlayRenderer, RenderGivesAJpeg640PxWide) {
  Overlay overlay;
  const std::vector<std::uint8_t> jpeg = overlay.renderer.render(plate_frame(), ball_at(kBallMm), maze_1());
  EXPECT_EQ(cv::imdecode(jpeg, cv::IMREAD_COLOR).cols, 640);  // IF-04
}

TEST(OverlayRenderer, ALargerFrameIsScaledDownAndTheOverlayFollows) {
  cv::Mat large;
  cv::resize(plate_frame(), large, cv::Size(), 2.0, 2.0, cv::INTER_NEAREST);
  Overlay overlay(large);
  const cv::Mat image = overlay.renderer.draw(large, ball_at(kBallMm), maze_1());
  EXPECT_EQ(image.size(), plate_frame().size());
  EXPECT_TRUE(has_colour(image, middle_of_the_east_side(cell_with_an_east_wall()), kOverlayWallBgr));
}

TEST(OverlayRenderer, TheFrameItIsGivenIsNotDrawnOn) {
  const cv::Mat before = plate_frame().clone();
  Overlay().draw();
  EXPECT_TRUE(is_same_image(plate_frame(), before));
}

TEST(OverlayRenderer, WallsExitAndBallAreDrawnWhereTheyAreOnThePlate) {
  OverlayExtras extras;
  extras.is_on_exit = true;
  const cv::Mat image = Overlay().draw(extras);
  EXPECT_TRUE(has_colour(image, middle_of_the_east_side(cell_with_an_east_wall()), kOverlayWallBgr));
  EXPECT_TRUE(has_colour(image, maze_1().exit_mm(), kOverlayExitBgr));  // filled while the ball is on the exit
  EXPECT_TRUE(has_colour(image, {kBallMm.x_mm + maze_1().ball_diameter_mm() / 2.0, kBallMm.y_mm}, kBallVisibleBgr));
}

TEST(OverlayRenderer, TheColourOfTheBallTellsSeenPredictedAndLost) {
  Overlay overlay;
  const BoardPoint edge_mm{kBallMm.x_mm + maze_1().ball_diameter_mm() / 2.0, kBallMm.y_mm};
  BallState ball = ball_at(kBallMm);
  ball.is_predicted = true;
  EXPECT_TRUE(has_colour(overlay.renderer.draw(plate_frame(), ball, maze_1()), edge_mm, kBallPredictedBgr));
  ball.is_visible = false;
  EXPECT_TRUE(has_colour(overlay.renderer.draw(plate_frame(), ball, maze_1()), edge_mm, kBallLostBgr));
}

TEST(OverlayRenderer, TheExitIsOnlyAnOutlineWhileTheBallIsNotOnIt) {
  const cv::Mat outline = Overlay().draw();
  EXPECT_TRUE(has_colour(outline, maze_1().exit_mm(), bgr_of(kExitHsv)));  // the green square of the plate itself
  EXPECT_TRUE(has_colour(outline, {maze_1().exit_mm().x_mm + maze_1().exit_radius_mm(), maze_1().exit_mm().y_mm},
                         kOverlayExitBgr));
}

TEST(OverlayRenderer, TheExitIsDrawnOnTheSelectedTarget) {
  OverlayExtras extras;
  extras.target_cell = Cell{6, 5};
  extras.is_on_exit = true;
  const cv::Mat image = Overlay().draw(extras);
  EXPECT_TRUE(has_colour(image, maze_1().cell_centre_mm(*extras.target_cell), kOverlayExitBgr));
  EXPECT_TRUE(has_colour(image, maze_1().exit_mm(), bgr_of(kExitHsv)));  // only the green square of the plate
}

TEST(OverlayRenderer, TheMarkersAreGreenWithAllFourFoundAndRedOtherwise) {
  Overlay overlay;
  const MarkerConfig& marker = config().markers.front();
  const BoardPoint left_side_mm{marker.centre_x_mm - config().marker_size_mm / 2.0, marker.centre_y_mm};
  EXPECT_TRUE(has_colour(overlay.draw(), left_side_mm, kMarkersFoundBgr));
  overlay.calibrator.update(grey_frame());  // no marker in this frame; the last homography is kept
  EXPECT_TRUE(has_colour(overlay.draw(), left_side_mm, kMarkersMissingBgr));
}

TEST(OverlayRenderer, DifferingWallsAreDrawnInRed) {
  const Cell cell = cell_with_an_east_wall();
  OverlayExtras extras;
  extras.differing_walls.push_back({cell, msg::WallSide::kE});
  EXPECT_TRUE(has_colour(Overlay().draw(extras), middle_of_the_east_side(cell), kDifferingWallBgr));
}

TEST(OverlayRenderer, AWallHitIsShownForAShortTime) {
  Overlay overlay;
  const Cell cell = cell_with_an_east_wall();
  msg::VisionEvent hit;
  hit.cell = cell;
  hit.wall_side = msg::WallSide::kE;
  overlay.renderer.show_wall_hits({hit});
  EXPECT_TRUE(has_colour(overlay.draw(), middle_of_the_east_side(cell), kWallHitBgr));
  overlay.now_s += kWallHitShowS * 1.2;
  EXPECT_TRUE(has_colour(overlay.draw(), middle_of_the_east_side(cell), kOverlayWallBgr));
}

TEST(OverlayRenderer, AFailedScanIsWrittenAtTheBottom) {
  Overlay overlay;
  OverlayExtras extras;
  extras.scan_failure_reason = msg::EditReason::kExitHidden;
  const cv::Mat plain = overlay.draw();
  const cv::Mat failed = overlay.draw(extras);
  const cv::Range text_rows(plain.rows - kBottomTextRows, plain.rows);
  const cv::Range other_rows(0, plain.rows - kBottomTextRows);
  EXPECT_FALSE(is_same_image(plain.rowRange(text_rows), failed.rowRange(text_rows)));
  EXPECT_TRUE(is_same_image(plain.rowRange(other_rows), failed.rowRange(other_rows)));
}

TEST(OverlayRenderer, WithoutTheMarkersOnlyTheFrameAndANoteAreShown) {
  Overlay overlay(grey_frame());
  OverlayExtras extras;
  extras.is_on_exit = true;
  const cv::Mat image = overlay.renderer.draw(grey_frame(), ball_at(kBallMm), maze_1(), extras);
  const cv::Range below_the_note(kBottomTextRows, image.rows);
  EXPECT_TRUE(is_same_image(image.rowRange(below_the_note), grey_frame().rowRange(below_the_note)));
  EXPECT_FALSE(is_same_image(image, grey_frame()));
}

TEST(OverlayRenderer, TheRouteIsDrawnFromTheBallWhileItIsVisible) {
  Overlay overlay;
  const BoardPoint target_mm{kBallMm.x_mm, kBallMm.y_mm + 50.0};
  const BoardPoint on_the_route_mm{kBallMm.x_mm, kBallMm.y_mm + 25.0};
  OverlayExtras extras;
  extras.route_points_mm = {target_mm};
  EXPECT_TRUE(has_colour(overlay.draw(extras), on_the_route_mm, kRouteBgr));
  BallState lost = ball_at(kBallMm);
  lost.is_visible = false;
  EXPECT_FALSE(has_colour(overlay.renderer.draw(plate_frame(), lost, maze_1(), extras), on_the_route_mm, kRouteBgr));
}

TEST(OverlayRenderer, TheDistancesAreWrittenInTheCells) {
  Overlay overlay;
  OverlayExtras extras;
  extras.distance_steps = build_distance_map(maze_1());
  EXPECT_FALSE(is_same_image(overlay.draw(), overlay.draw(extras)));
}

}  // namespace
}  // namespace ondos::vision::tests
