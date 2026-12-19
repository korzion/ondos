// The simulated clips of C-T1 (#307): the ball resting at the positions of the sheet, as
// vision/fixtures/C-T1/simulate_clips.py draws them, until real clips exist.
//
// ASSUMPTION (#53): no real clip has been recorded yet. The sheet (c_t1_sheet.h) and the ball are drawn through a small
// pinhole camera of their own: it looks straight down, has no lens distortion and sees the plate tilted by tilt_x_deg
// and tilt_y_deg. It does not use BoardCalibrator or BallTracker, so a test that checks them against the known ball
// positions does not grade the code with itself. The same seed always gives the same frames.
//
// Pixel convention: the camera formula gives pixel coordinates that are used as they are, for the sheet and the ball
// alike, so both share one convention and the calibration of Vision absorbs any constant offset.
//
// The frames go to a function (FrameSink); the C-T1 test hands them to the clip writer of #299.
#pragma once

#include <functional>
#include <opencv2/core.hpp>
#include <random>
#include <string>
#include <vector>

#include "c_t1_sheet.h"
#include "ondos/json.h"

namespace ondos::vision::tests {

// About twice the camera's density (1.9 px/mm in the default set-up), so the warp keeps detail.
constexpr double kTexturePxPerMm = 4.0;

// The "simulation" of a C-T1 run in params.json.
struct Simulation {
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
  double camera_height_mm = 0.0;
  double camera_x_mm = 0.0;
  double camera_y_mm = 0.0;
  double horizontal_fov_deg = 0.0;
  int frame_width_px = 0;
  int frame_height_px = 0;
  double fps_hz = 0.0;
  double seconds_per_position = 0.0;
  double seconds_between_positions = 0.0;
  double placement_error_mm = 0.0;
  double noise_sigma = 0.0;
  int seed = 0;
};

// Where in the clip the ball rests at one position (first and last frame, both included).
struct Placement {
  std::string position;
  int first_frame = 0;
  int last_frame = 0;
};

// The pixel and the depth of a board point seen by the camera.
struct Projection {
  double column = 0.0;
  double row = 0.0;
  double depth_mm = 0.0;
};

// Gets each frame of the clip with its time from the first frame.
using FrameSink = std::function<void(const cv::Mat& frame, double t_s)>;

// Checks and reads the fields. A missing field throws std::out_of_range ("simulation field 'seed' is missing", the
// KeyError of Python); a value that is not a number or is out of range throws std::invalid_argument with the text of
// Python's ValueError.
Simulation check_simulation(const Json& simulation);

// R = Ry(tilt_y) Rx(tilt_x) about the board origin; positive tilt_x lifts the far (+y) edge, positive tilt_y the left
// (-x) edge.
cv::Matx33d tilt_matrix(double tilt_x_deg, double tilt_y_deg);
double focal_length_px(const Simulation& simulation);
// Pixel column, row and depth (mm) of a board point (z up from the plate) seen by the camera.
Projection project_point(const Simulation& simulation, const cv::Matx33d& rotation, const cv::Vec3d& point_mm);
// The frame without the ball: the sheet warped to its place, dark grey around it. Drawn once per clip.
cv::Mat background_frame(const Sheet& sheet, const Simulation& simulation, const cv::Matx33d& rotation);
// The red of the ball (HSV 0, 255, 200).
cv::Vec3b ball_colour_bgr();
// Filled disc at the projected ball centre. A sphere seen off the axis is a slightly stretched ellipse; the difference
// is far below the 3 mm target, so a circle is drawn.
void draw_ball(cv::Mat& frame, const Simulation& simulation, const cv::Matx33d& rotation, const cv::Vec3d& centre_mm,
               double ball_diameter_mm);
// Normal noise on every pixel value, rounded and clipped to 0-255. C++'s random numbers: the noise differs from
// Python's (numpy) on purpose; with noise_sigma 0 the frame is unchanged.
cv::Mat add_noise(const cv::Mat& frame, double noise_sigma, std::mt19937& random);
// The ball is absent for seconds_between_positions before each position (a hand carries it there).
std::vector<Placement> placements(const Sheet& sheet, const Simulation& simulation);
// Draws one clip into sink and returns its placements.
std::vector<Placement> simulate_clip(const Sheet& sheet, const Json& simulation, double ball_diameter_mm,
                                     const FrameSink& sink);

}  // namespace ondos::vision::tests
