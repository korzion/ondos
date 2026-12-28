// OverlayRenderer of C · Vision (design document C.5): draws the maze, the ball and the markers on a small copy of the
// camera frame, for vision/image (vision/overlay_renderer.py).
//
// The overlay is drawn in the camera's view: board positions on the plate plane go through the inverse of the marker
// homography (BoardCalibrator::to_image_px), so a wrong calibration shows as walls that miss the real ones.
//
// ASSUMPTIONS (#52):
// - render(frame, state, maze) keeps the C.5 signature and also takes OverlayExtras, what the demo shows besides them.
//   draw() gives the image before the JPEG encoding.
// - show_wall_hits() is an addition to C.5: a wall hit is drawn for kWallHitShowS after it was found.
// - The ball size comes from the maze and from the ball_diameter_mm variable before the first maze, as in BallTracker.
#pragma once

#include <cstdint>
#include <functional>
#include <opencv2/core.hpp>
#include <optional>
#include <string>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/maze_scan_path.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

constexpr int kOverlayWidthPx = 640;  // IF-04: vision/image is 640 px wide
constexpr double kWallHitShowS = 0.5;

// Colours of the overlay (BGR), chosen to be seen on the black plate with white walls.
const cv::Scalar kMarkersFoundBgr(0, 200, 0);
const cv::Scalar kMarkersMissingBgr(0, 0, 255);
const cv::Scalar kOverlayWallBgr(255, 160, 0);
const cv::Scalar kDifferingWallBgr(0, 0, 255);
const cv::Scalar kWallHitBgr(0, 140, 255);
const cv::Scalar kOverlayExitBgr(0, 230, 0);
const cv::Scalar kRouteBgr(255, 0, 255);
const cv::Scalar kBallVisibleBgr(0, 255, 255);
const cv::Scalar kBallPredictedBgr(0, 160, 255);
const cv::Scalar kBallLostBgr(160, 160, 160);
const cv::Scalar kWarningBgr(0, 0, 255);

// What VisionNode knows besides the frame, the ball and the maze.
struct OverlayExtras {
  std::vector<BoardPoint> route_points_mm;
  std::optional<DistanceMap> distance_steps;
  std::optional<Cell> target_cell;  // the selected target; empty = the exit marker
  bool is_on_exit = false;
  std::vector<DifferingWall> differing_walls;
  std::optional<msg::EditReason> scan_failure_reason;
};

// Draws the overlay on a kOverlayWidthPx wide copy of the frame and encodes it as JPEG.
class OverlayRenderer {
 public:
  using Clock = std::function<double()>;  // laptop time in s, for how long a wall hit is shown

  // calibrator and variables must outlive the renderer: both are read at every image.
  OverlayRenderer(const BoardCalibrator& calibrator, const VisionVariables& variables, Clock clock);

  // The overlay as JPEG bytes (the vision/image payload).
  std::vector<std::uint8_t> render(const cv::Mat& frame, const BallState& state, const std::optional<MazeGrid>& maze,
                                   const OverlayExtras& extras = {});
  // The kOverlayWidthPx wide colour copy of the frame (grey or BGR) with the overlay.
  cv::Mat draw(const cv::Mat& frame, const BallState& state, const std::optional<MazeGrid>& maze,
               const OverlayExtras& extras = {});

  // vision/event wall hits found now; each is drawn for kWallHitShowS.
  void show_wall_hits(const std::vector<msg::VisionEvent>& events);

 private:
  class Canvas;  // draws board positions on the small image, defined in overlay_renderer.cpp

  struct WallHit {
    double found_s = 0.0;
    Cell cell;
    msg::WallSide side = msg::WallSide::kN;
  };

  void draw_markers(const Canvas& canvas) const;
  void draw_maze(const Canvas& canvas, const MazeGrid& maze, const OverlayExtras& extras) const;
  static void draw_distances(const Canvas& canvas, const MazeGrid& maze, const DistanceMap& steps);
  void draw_ball(const Canvas& canvas, const BallState& state, const std::optional<MazeGrid>& maze,
                 const std::vector<BoardPoint>& route_points_mm) const;
  void forget_old_wall_hits();
  [[nodiscard]] std::vector<std::string> status_lines(const std::optional<MazeGrid>& maze) const;

  const BoardCalibrator& calibrator_;
  const VisionVariables& variables_;
  Clock clock_;
  std::vector<WallHit> wall_hits_;
};

}  // namespace ondos::vision
