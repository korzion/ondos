// AxisKalman: one axis of the ball filter. One measurement per frame; the frame period 1/32 s is exact in binary.
#include <gtest/gtest.h>

#include <vector>

#include "ondos/axis_kalman.h"

namespace ondos {
namespace {

constexpr double kFrameS = 1.0 / 32.0;
constexpr double kProcessNoiseMm2PerS3 = 10'000.0;  // the process noise of the ball filter at filter_noise = 1

// The first measurement starts the track; gives the filtered position of every frame.
std::vector<double> track(AxisKalman& axis, const std::vector<double>& positions_mm, double frame_s = kFrameS) {
  axis.start(positions_mm.front());
  std::vector<double> filtered_mm{axis.position_mm()};
  for (std::size_t frame = 1; frame < positions_mm.size(); ++frame) {
    axis.predict(frame_s, kProcessNoiseMm2PerS3);
    axis.correct(positions_mm[frame]);
    filtered_mm.push_back(axis.position_mm());
  }
  return filtered_mm;
}

std::vector<double> steady_motion_mm(int frames, double mm_per_frame) {
  std::vector<double> positions_mm;
  for (int frame = 0; frame < frames; ++frame) {
    positions_mm.push_back(mm_per_frame * frame);
  }
  return positions_mm;
}

TEST(AxisKalman, TwoFramesGiveTheNumbersOfTheWorkedExample) {
  // Worked by hand with the matrix form of the filter: measurement variance 1, start variances (1, 300^2),
  // dt = 1 s and process noise 3, so that Q = [[1, 1.5], [1.5, 3]].
  AxisKalman axis;
  axis.start(0.0);
  axis.predict(1.0, 3.0);
  axis.correct(10.0);
  EXPECT_NEAR(axis.position_mm(), 9.999888893, 1e-8);
  EXPECT_NEAR(axis.velocity_mm_s(), 9.999833339, 1e-8);
  axis.predict(1.0, 3.0);
  axis.correct(22.0);
  EXPECT_NEAR(axis.position_mm(), 21.749963109, 1e-8);
  EXPECT_NEAR(axis.velocity_mm_s(), 11.375025824, 1e-8);
}

TEST(AxisKalman, AStartedAxisIsAtTheMeasurementAndAtRest) {
  AxisKalman axis;
  axis.start(12.5);
  EXPECT_EQ(axis.position_mm(), 12.5);
  EXPECT_EQ(axis.velocity_mm_s(), 0.0);
}

TEST(AxisKalman, ARestartedAxisBehavesLikeANewOne) {
  AxisKalman used_axis;
  AxisKalman new_axis;
  track(used_axis, steady_motion_mm(40, 2.0));
  EXPECT_EQ(track(used_axis, {5.0, 6.0, 8.0}), track(new_axis, {5.0, 6.0, 8.0}));
  EXPECT_EQ(used_axis.velocity_mm_s(), new_axis.velocity_mm_s());
}

TEST(AxisKalman, TheVelocityOfASteadyMotionIsFound) {
  AxisKalman axis;
  track(axis, steady_motion_mm(40, 2.0));  // 2 mm per frame = 64 mm/s
  EXPECT_NEAR(axis.velocity_mm_s(), 64.0, 0.64);
  EXPECT_NEAR(axis.position_mm(), 78.0, 0.05);
}

TEST(AxisKalman, ADroppedFrameDoesNotDisturbASteadyMotion) {
  AxisKalman axis;
  track(axis, steady_motion_mm(20, 2.0));
  axis.predict(2 * kFrameS, kProcessNoiseMm2PerS3);  // frame 20 is missing
  axis.correct(2.0 * 21);
  EXPECT_NEAR(axis.velocity_mm_s(), 64.0, 0.64);
  EXPECT_NEAR(axis.position_mm(), 42.0, 0.05);
}

TEST(AxisKalman, AfterALongerGapAMeasurementIsTrustedMore) {
  const auto position_after_gap_mm = [](int gap_frames) {
    AxisKalman axis;
    track(axis, std::vector<double>(20, 0.0));
    axis.predict(gap_frames * kFrameS, kProcessNoiseMm2PerS3);
    axis.correct(5.0);
    return axis.position_mm();
  };
  EXPECT_LT(position_after_gap_mm(1), position_after_gap_mm(6));
  EXPECT_LT(position_after_gap_mm(6), 5.0);
}

}  // namespace
}  // namespace ondos
