// FrameStats of C · Vision: the frame rate and the frame age of vision/status (IF-04), as vision/frame_stats.py.
#pragma once

#include <deque>

namespace ondos::vision {

constexpr double kStatsWindowS = 1.0;  // vision/status: the frame rate now and the mean frame age of the last second

// Time since a frame arrived at the laptop (IF-04 frame_age_ms); never below 0.
[[nodiscard]] double frame_age_ms(double t_arrival_s, double now_s);

// Frame rate and mean frame age over the last kStatsWindowS, from the frames' arrival times.
class FrameStats {
 public:
  // A frame that arrived at t_arrival_s and was finished at t_done_s (laptop clock).
  void record_frame(double t_arrival_s, double t_done_s);
  [[nodiscard]] double fps_hz(double now_s);
  // 0 when no frame arrived in the last kStatsWindowS.
  [[nodiscard]] double mean_frame_age_ms(double now_s);

 private:
  struct Frame {
    double t_arrival_s = 0.0;
    double frame_age_ms = 0.0;
  };

  void drop_frames_before(double oldest_s);

  std::deque<Frame> frames_;
};

}  // namespace ondos::vision
