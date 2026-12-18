// Unit tests of OutputShaper (ported from auto-controller/tests/test_output_shaper.py).
#include "ondos/auto_controller/output_shaper.h"

#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>

namespace ondos::auto_controller {
namespace {

constexpr double kMaxTiltDeg = 5.0;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
const OutputLimits kBoundsOnly{kMaxTiltDeg, std::nullopt};

OutputLimits smoothing(double pct) { return OutputLimits{kMaxTiltDeg, pct}; }

TargetTiltDeg shape_twice(const TargetTiltDeg& first, const TargetTiltDeg& second, const OutputLimits& limits) {
  OutputShaper shaper;
  shaper.shape(first, limits);
  return shaper.shape(second, limits);
}

void expect_tilt(const TargetTiltDeg& got, double x_deg, double y_deg) {
  EXPECT_DOUBLE_EQ(got.target_tilt_x_deg, x_deg);
  EXPECT_DOUBLE_EQ(got.target_tilt_y_deg, y_deg);
}

TEST(OutputShaper, ActionIsBoundedToMaxTilt) {
  expect_tilt(OutputShaper().shape({7.0, -9.0}, kBoundsOnly), 5.0, -5.0);
}

TEST(OutputShaper, ActionWithinBoundsPassesUnchanged) {
  expect_tilt(OutputShaper().shape({1.5, -2.5}, kBoundsOnly), 1.5, -2.5);
}

TEST(OutputShaper, WithoutSmoothingPctTheActionIsNotSmoothed) {
  expect_tilt(shape_twice({1.0, 0.0}, {3.0, 0.0}, kBoundsOnly), 3.0, 0.0);
}

TEST(OutputShaper, FirstActionIsNotSmoothed) {
  expect_tilt(OutputShaper().shape({3.0, -1.0}, smoothing(50.0)), 3.0, -1.0);
}

TEST(OutputShaper, SmoothingMixesPreviousOutputAndAction) {
  // 1·0.5 + 3·0.5 = 2
  expect_tilt(shape_twice({1.0, 0.0}, {3.0, 0.0}, smoothing(50.0)), 2.0, 0.0);
}

TEST(OutputShaper, SmoothedValueIsBounded) {
  // 5·0.5 + 9·0.5 = 7, bounded to 5
  expect_tilt(shape_twice({5.0, 0.0}, {9.0, 0.0}, smoothing(50.0)), 5.0, 0.0);
}

TEST(OutputShaper, SmoothingPctIsLimitedTo0To100) {
  expect_tilt(shape_twice({1.0, 0.0}, {3.0, 0.0}, smoothing(150.0)), 1.0, 0.0);  // 100: keeps the previous output
  expect_tilt(shape_twice({1.0, 0.0}, {3.0, 0.0}, smoothing(-50.0)), 3.0, 0.0);  // 0: no smoothing
}

TEST(OutputShaper, ResetForgetsThePreviousOutput) {
  OutputShaper shaper;
  shaper.shape({1.0, 0.0}, smoothing(50.0));
  shaper.reset();
  expect_tilt(shaper.shape({3.0, 0.0}, smoothing(50.0)), 3.0, 0.0);
}

TEST(OutputShaper, NonFiniteActionIsRefused) {
  EXPECT_THROW(OutputShaper().shape({kNaN, 0.0}, kBoundsOnly), std::invalid_argument);
  EXPECT_THROW(OutputShaper().shape({0.0, kInf}, kBoundsOnly), std::invalid_argument);
}

TEST(OutputShaper, InvalidMaxTiltIsRefused) {
  EXPECT_THROW(OutputShaper().shape({1.0, 0.0}, OutputLimits{-5.0, std::nullopt}), std::invalid_argument);
  EXPECT_THROW(OutputShaper().shape({1.0, 0.0}, OutputLimits{kNaN, std::nullopt}), std::invalid_argument);
}

TEST(OutputShaper, MissingMaxTiltIsRefused) {
  EXPECT_THROW(OutputShaper().shape({1.0, 0.0}, OutputLimits{}), std::invalid_argument);
}

TEST(OutputShaper, RefusedActionKeepsThePreviousOutput) {
  OutputShaper shaper;
  shaper.shape({1.0, 0.0}, smoothing(50.0));
  EXPECT_THROW(shaper.shape({kNaN, 0.0}, smoothing(50.0)), std::invalid_argument);
  expect_tilt(shaper.shape({3.0, 0.0}, smoothing(50.0)), 2.0, 0.0);
}

}  // namespace
}  // namespace ondos::auto_controller
