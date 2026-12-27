// Unit tests of FrameStats (vision/tests/test_frame_stats.py).
#include <gtest/gtest.h>

#include <cmath>

#include "ondos/vision/frame_stats.h"

namespace ondos::vision {
namespace {

constexpr double kStartS = 1000.0;
constexpr double kFrameRateHz = 30.0;
constexpr double kFrameAgeMs = 12.0;

// Frames at kFrameRateHz with kFrameAgeMs each; the arrival time of the last one.
double record_frames(FrameStats& stats, double duration_s) {
  const double period_s = 1.0 / kFrameRateHz;
  double t_s = kStartS;
  const long frame_count = std::lround(duration_s * kFrameRateHz);
  for (long index = 0; index < frame_count; ++index) {
    t_s = kStartS + static_cast<double>(index) * period_s;
    stats.record_frame(t_s, t_s + kFrameAgeMs / 1000.0);
  }
  return t_s;
}

TEST(FrameStats, RateAndAgeOverTheLastSecond) {
  FrameStats stats;
  const double last_s = record_frames(stats, 3.0);
  EXPECT_NEAR(stats.fps_hz(last_s), kFrameRateHz, 1.0);
  EXPECT_NEAR(stats.mean_frame_age_ms(last_s), kFrameAgeMs, 1e-9);
}

TEST(FrameStats, NoFramesGivesZero) {
  FrameStats stats;
  const double last_s = record_frames(stats, 1.0);
  EXPECT_EQ(stats.fps_hz(last_s + 2.0), 0.0);
  EXPECT_EQ(stats.mean_frame_age_ms(last_s + 2.0), 0.0);
}

TEST(FrameStats, FrameAgeIsTheTimeSinceTheFrameArrived) {
  EXPECT_NEAR(frame_age_ms(kStartS, kStartS + 0.025), 25.0, 1e-9);
}

TEST(FrameStats, FrameAgeIsNeverNegative) { EXPECT_EQ(frame_age_ms(kStartS, kStartS - 0.5), 0.0); }

}  // namespace
}  // namespace ondos::vision
