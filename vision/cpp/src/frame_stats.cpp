#include "ondos/vision/frame_stats.h"

#include <algorithm>

namespace ondos::vision {
namespace {

constexpr double kMsPerS = 1000.0;

}  // namespace

double frame_age_ms(double t_arrival_s, double now_s) { return std::max(0.0, (now_s - t_arrival_s) * kMsPerS); }

void FrameStats::record_frame(double t_arrival_s, double t_done_s) {
  frames_.push_back(Frame{t_arrival_s, frame_age_ms(t_arrival_s, t_done_s)});
  drop_frames_before(t_arrival_s - kStatsWindowS);
}

double FrameStats::fps_hz(double now_s) {
  drop_frames_before(now_s - kStatsWindowS);
  return static_cast<double>(frames_.size()) / kStatsWindowS;
}

double FrameStats::mean_frame_age_ms(double now_s) {
  drop_frames_before(now_s - kStatsWindowS);
  if (frames_.empty()) {
    return 0.0;
  }
  double sum_ms = 0.0;
  for (const Frame& frame : frames_) {
    sum_ms += frame.frame_age_ms;
  }
  return sum_ms / static_cast<double>(frames_.size());
}

void FrameStats::drop_frames_before(double oldest_s) {
  while (!frames_.empty() && frames_.front().t_arrival_s <= oldest_s) {
    frames_.pop_front();
  }
}

}  // namespace ondos::vision
