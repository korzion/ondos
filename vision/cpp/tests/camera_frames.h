// Synthetic camera frames of a maze plate, as vision/tests/camera_frames.py (#298): the plate of scene() and the
// 4 ArUco markers, as a camera above the plate sees them, under a given light.
//
// scene() gives the rectified top-down image that MazeReader reads; this file puts it into a whole camera frame, so
// BoardCalibrator, MazeReader and VisionNode run on it as on a real frame. A hand can be drawn over the plate.
//
// The functions that need the Vision configuration take it as a template parameter: any type with frame_width_px,
// frame_height_px, marker_dictionary, marker_size_mm and markers (MarkerConfig), so the VisionConfig of #300 is passed
// as it is. They forward to the overloads that take those fields one by one.
#pragma once

#include <opencv2/core.hpp>
#include <optional>
#include <string>
#include <vector>

#include "maze_layouts.h"
#include "ondos/board_point.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision::tests {

constexpr double kDefaultPxPerMm = 1.4;  // the plate with its markers fills most of a 640 x 480 frame

// Where the plate is in the frame: the shift of its centre from the frame centre, its turn around the camera axis,
// and a small perspective as from a camera that is not exactly above the plate centre (w = 1 + p * y_mm).
struct CameraPose {
  double shift_x_px = 0.0;
  double shift_y_px = 0.0;
  double rotation_deg = 0.0;
  double perspective_per_mm = 0.0;
  double px_per_mm = kDefaultPxPerMm;
};

// Brightness (gain, offset), camera noise and focus blur of a frame; the noise follows the seed (C++'s random
// numbers, not Python's).
struct Lighting {
  double gain = 1.0;
  double offset = 0.0;
  double noise_sigma = 0.0;
  double blur_sigma_px = 0.0;
  unsigned int seed = 0;
};

// A polygon of board points (mm).
using PolygonMm = std::vector<BoardPoint>;

// A BGR camera frame of the plate with this maze (and the ball, when ball_mm is given).
cv::Mat camera_frame(const MazeGrid& maze, cv::Size frame_size_px, const std::string& marker_dictionary,
                     double marker_size_mm, const std::vector<MarkerConfig>& markers, const CameraPose& pose = {},
                     const Lighting& lighting = {}, std::optional<BoardPoint> ball_mm = std::nullopt);

template <typename Config>
cv::Mat camera_frame(const MazeGrid& maze, const Config& config, const CameraPose& pose = {},
                     const Lighting& lighting = {}, std::optional<BoardPoint> ball_mm = std::nullopt) {
  return camera_frame(maze, {config.frame_width_px, config.frame_height_px}, config.marker_dictionary,
                      config.marker_size_mm, config.markers, pose, lighting, ball_mm);
}

// Board mm -> frame pixels: board +x to the right and +y up in the frame, the plate centre at the frame centre plus
// the shift, turned by rotation_deg, with the perspective of the pose.
cv::Matx33d board_to_pixel_matrix(cv::Size frame_size_px, const CameraPose& pose);

template <typename Config>
cv::Matx33d board_to_pixel_matrix(const Config& config, const CameraPose& pose) {
  return board_to_pixel_matrix({config.frame_width_px, config.frame_height_px}, pose);
}

// The frame under this light: gain and offset, camera noise, then focus blur. camera_frame() applies it; a test that
// draws more on a frame (a hand) makes the frame with Lighting() and applies its light afterwards.
cv::Mat apply_lighting(const cv::Mat& frame, const Lighting& lighting);

// The hand seen from above, in board mm around the palm centre: the palm, four fingers towards -x and the arm
// towards +x (it comes in from the right edge of the plate).
constexpr double kHandPalmHalfLengthMm = 45.0;
constexpr double kHandPalmHalfWidthMm = 50.0;
constexpr int kHandFingerCount = 4;
constexpr double kHandFingerWidthMm = 16.0;
constexpr double kHandFingerLengthMm = 65.0;
constexpr double kHandFingerRootFraction = 0.6;  // fingers start this part of the palm half length from its centre
constexpr double kHandArmHalfWidthMm = 30.0;
constexpr double kHandArmLengthMm = 250.0;  // past the plate edge
// How far the fingertips reach towards -x from the palm centre.
constexpr double kHandReachMm = kHandFingerRootFraction * kHandPalmHalfLengthMm + kHandFingerLengthMm;
constexpr int kOutlinePoints = 32;  // a round outline (palm, ball) is a polygon, so it is projected like the plate

// An ellipse around centre_mm as a polygon of board points.
PolygonMm outline_mm(BoardPoint centre_mm, double half_x_mm, double half_y_mm);

// The polygons of the hand (palm, fingers, arm) with the palm centre at centre_mm.
std::vector<PolygonMm> hand_polygons_mm(BoardPoint centre_mm);

// The frame pixels (1, else 0; CV_8UC1 of the frame's size) that the board polygons cover.
cv::Mat polygon_mask(const std::vector<PolygonMm>& polygons_mm, cv::Size frame_size_px, const CameraPose& pose = {});

template <typename Config>
cv::Mat polygon_mask(const std::vector<PolygonMm>& polygons_mm, const Config& config, const CameraPose& pose = {}) {
  return polygon_mask(polygons_mm, {config.frame_width_px, config.frame_height_px}, pose);
}

}  // namespace ondos::vision::tests
