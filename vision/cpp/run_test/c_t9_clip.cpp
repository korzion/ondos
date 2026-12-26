#include "c_t9_clip.h"

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "camera_frames.h"
#include "clip_helpers.h"
#include "input_fields.h"
#include "ondos/vision/clip_writer.h"
#include "python_random.h"

namespace ondos::vision::requirement_tests {
namespace {

constexpr double kPi = 3.14159265358979323846;

using tests::number;
using tests::whole_number;

// sin(2 pi t / period): the swing of the tilt, the ball and the shadow.
double swing(double t_s, double period_s) { return std::sin(2 * kPi * t_s / period_s); }

// The pixels of frame under mask (CV_8UC1, not 0) times gain, cut to whole levels as numpy's astype(np.uint8) does.
void darken(cv::Mat& frame, const cv::Mat& mask, double gain) {
  for (int row = 0; row < frame.rows; ++row) {
    const auto* in_mask = mask.ptr<unsigned char>(row);
    auto* pixel = frame.ptr<cv::Vec3b>(row);
    for (int column = 0; column < frame.cols; ++column) {
      if (in_mask[column] != 0) {
        for (int channel = 0; channel < 3; ++channel) {
          pixel[column][channel] = static_cast<unsigned char>(pixel[column][channel] * gain);
        }
      }
    }
  }
}

}  // namespace

SyntheticClip synthetic_clip(const Json& synthetic) {
  SyntheticClip clip;
  clip.seed = static_cast<std::uint32_t>(whole_number(synthetic, "seed", 0));
  clip.fps_hz = number(synthetic, "fps_hz", 1.0);
  clip.still_s = number(synthetic, "still_s", 0.0);
  clip.play_s = number(synthetic, "play_s", 0.0);
  clip.jitter_ms = number(synthetic, "jitter_ms", 0.0);
  clip.noise_sigma = number(synthetic, "noise_sigma", 0.0);
  clip.blur_sigma_px = number(synthetic, "blur_sigma_px", 0.0);
  clip.max_perspective_per_mm = number(synthetic, "max_perspective_per_mm", 0.0);
  clip.max_rotation_deg = number(synthetic, "max_rotation_deg", 0.0);
  clip.ball_radius_mm = number(synthetic, "ball_radius_mm", 0.0);
  clip.shadow_reach_mm = number(synthetic, "shadow_reach_mm", 0.0);
  for (const auto& [name, value] : {std::pair<const char*, double*>{"tilt_period_s", &clip.tilt_period_s},
                                    {"ball_period_s", &clip.ball_period_s},
                                    {"shadow_period_s", &clip.shadow_period_s}}) {
    *value = number(synthetic, name, 0.0);
    if (*value <= 0) {
      throw tests::InputError(std::string(name) + " must be above 0");
    }
  }
  clip.shadow_y_mm = number(synthetic, "shadow_y_mm");
  clip.shadow_gain = number(synthetic, "shadow_gain", 0.0);
  if (clip.shadow_gain > 1.0) {
    throw tests::InputError("shadow_gain must be from 0 to 1 (a shadow only darkens)");
  }
  return clip;
}

cv::Mat c_t9_synthetic_frame(double t_s, const MazeGrid& maze, const VisionConfig& config,
                             const SyntheticClip& synthetic, int frame_index) {
  const double play_s = std::max(0.0, t_s - synthetic.still_s);
  const double tilt = play_s > 0 ? swing(play_s, synthetic.tilt_period_s) : 0.0;
  tests::CameraPose pose;
  pose.perspective_per_mm = synthetic.max_perspective_per_mm * tilt;
  pose.rotation_deg = synthetic.max_rotation_deg * tilt;
  BoardPoint ball_mm{synthetic.ball_radius_mm, 0.0};
  if (play_s > 0) {
    const double angle = 2 * kPi * play_s / synthetic.ball_period_s;
    ball_mm = {synthetic.ball_radius_mm * std::cos(angle), synthetic.ball_radius_mm * std::sin(angle)};
  }
  cv::Mat frame = tests::camera_frame(maze, config, pose, tests::Lighting{}, ball_mm);
  if (play_s > 0) {
    // the shadow crosses the plate from +x to -x and back, at y = shadow_y_mm
    const BoardPoint shadow_mm{synthetic.shadow_reach_mm * swing(play_s, synthetic.shadow_period_s),
                               synthetic.shadow_y_mm};
    darken(frame, tests::polygon_mask(tests::hand_polygons_mm(shadow_mm), config, pose), synthetic.shadow_gain);
  }
  tests::Lighting light;
  light.noise_sigma = synthetic.noise_sigma;
  light.blur_sigma_px = synthetic.blur_sigma_px;
  light.seed = synthetic.seed + static_cast<unsigned int>(frame_index);
  return tests::apply_lighting(frame, light);
}

void write_c_t9_clip(const std::filesystem::path& clip_dir, const MazeGrid& maze, const VisionConfig& config,
                     const SyntheticClip& synthetic) {
  const int frame_count =
      static_cast<int>(std::nearbyint((synthetic.still_s + synthetic.play_s) * synthetic.fps_hz));
  tests::PythonRandom random(synthetic.seed);
  const std::vector<double> times_s =
      tests::jittered_arrival_times_s(frame_count, synthetic.fps_hz, synthetic.jitter_ms, random);
  ClipWriter writer(clip_dir, synthetic.fps_hz);
  for (int index = 0; index < frame_count; ++index) {
    const double t_s = times_s[static_cast<std::size_t>(index)];
    writer.write(c_t9_synthetic_frame(t_s, maze, config, synthetic, index), t_s);
  }
  writer.close();
}

}  // namespace ondos::vision::requirement_tests
