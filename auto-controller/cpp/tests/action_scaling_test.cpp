// Unit tests of to_target_tilt_deg (ported from auto-controller/ai/tests/test_action_scaling.py).
#include "ondos/auto_controller/action_scaling.h"

#include <gtest/gtest.h>

namespace ondos::auto_controller {
namespace {

void expect_tilt(const TargetTiltDeg& got, double x_deg, double y_deg) {
  EXPECT_DOUBLE_EQ(got.target_tilt_x_deg, x_deg);
  EXPECT_DOUBLE_EQ(got.target_tilt_y_deg, y_deg);
}

TEST(ActionScaling, FullActionGivesMaxTilt) {
  expect_tilt(to_target_tilt_deg({1.0, -1.0}, 10.0, kFullTiltScalePct), 10.0, -10.0);
}

TEST(ActionScaling, TiltScalePctScalesTheTilt) {
  expect_tilt(to_target_tilt_deg({0.5, 0.25}, 12.0, 50.0), 3.0, 1.5);
}

TEST(ActionScaling, ZeroActionGivesALevelPlate) {
  expect_tilt(to_target_tilt_deg({0.0, 0.0}, 10.0, kFullTiltScalePct), 0.0, 0.0);
}

TEST(ActionScaling, ResultIsNotClampedOutputShaperBoundsIt) {
  expect_tilt(to_target_tilt_deg({1.5, -2.0}, 10.0, kFullTiltScalePct), 15.0, -20.0);
}

}  // namespace
}  // namespace ondos::auto_controller
