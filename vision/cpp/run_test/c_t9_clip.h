// The synthetic clip of C-T9 (#305), as _c_t9_synthetic_frame and _c_t9_write_synthetic_clip of vision/run_test.py:
// the plate is still for still_s (Vision reads the maze by itself), then for play_s it tilts (a perspective and a turn
// that swing with tilt_period_s), the ball rolls round a circle and the shadow of a hand above the plate crosses it
// (the hand outline, darker by shadow_gain). No hand is ever on the plate.
//
// The frames are those of Python up to the camera noise: camera_frames.cpp draws its noise with C++'s random numbers
// (#298). The arrival times are Python's: PythonRandom with the seed.
#pragma once

#include <cstdint>
#include <filesystem>
#include <opencv2/core.hpp>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision::requirement_tests {

// The "synthetic" fields of params.json (vision/fixtures/C-T9/README.md).
struct SyntheticClip {
  std::uint32_t seed = 0;
  double fps_hz = 0.0;
  double jitter_ms = 0.0;
  double noise_sigma = 0.0;
  double blur_sigma_px = 0.0;
  double still_s = 0.0;
  double play_s = 0.0;
  double tilt_period_s = 0.0;
  double max_perspective_per_mm = 0.0;
  double max_rotation_deg = 0.0;
  double ball_radius_mm = 0.0;
  double ball_period_s = 0.0;
  double shadow_gain = 0.0;
  double shadow_y_mm = 0.0;
  double shadow_reach_mm = 0.0;
  double shadow_period_s = 0.0;
};

// Checks and reads the fields, as _c_t9_check_synthetic. A missing field throws MissingFieldError, a wrong value
// InputError with Python's text.
SyntheticClip synthetic_clip(const Json& synthetic);

// The frame of the clip at t_s (frame_index seeds its noise).
cv::Mat c_t9_synthetic_frame(double t_s, const MazeGrid& maze, const VisionConfig& config,
                             const SyntheticClip& synthetic, int frame_index);

// Writes the whole clip (video.avi, arrival_times.csv) frame by frame into clip_dir.
void write_c_t9_clip(const std::filesystem::path& clip_dir, const MazeGrid& maze, const VisionConfig& config,
                     const SyntheticClip& synthetic);

}  // namespace ondos::vision::requirement_tests
