// Unit tests of ObservationBuilder and ObservationScales (ported from
// auto-controller/ai/tests/test_observation_builder.py, same inputs).
#include "ondos/auto_controller/observation_builder.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

namespace ondos::auto_controller {
namespace {

constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();
const ObservationScales kScales{100.0, 10.0, 50.0};
const TargetTiltDeg kPreviousAction{5.0, -1.0};
const std::vector<BoardPoint> kTargets{{30.0, -10.0}, {30.0, 40.0}, {80.0, 40.0}};

// The weight files' input_keys (auto-controller/ai/models/*.weights.json), in their alphabetical order.
const std::vector<std::string> kWeightFileInputKeys{"target_points_mm",  "target_tilt_x_deg", "target_tilt_y_deg",
                                                    "tilt_x_deg",        "tilt_y_deg",        "vx_mm_s",
                                                    "vy_mm_s"};

msg::VisionBall ball_at(double x_mm, double y_mm) {
  msg::VisionBall ball;
  ball.x_mm = x_mm;
  ball.y_mm = y_mm;
  ball.vx_mm_s = 50.0;
  ball.vy_mm_s = -25.0;
  return ball;
}

msg::PlatformState tilt_of(double x_deg, double y_deg) {
  msg::PlatformState tilt;
  tilt.tilt_x_deg = x_deg;
  tilt.tilt_y_deg = y_deg;
  return tilt;
}

const msg::VisionBall kBall = ball_at(20.0, -10.0);
const msg::PlatformState kTilt = tilt_of(2.0, -4.0);

Observation build(const msg::VisionBall& ball = kBall, const msg::PlatformState& tilt = kTilt,
                  const std::vector<BoardPoint>& targets = kTargets) {
  return ObservationBuilder(kScales).build(ball, tilt, kPreviousAction, targets);
}

void expect_points(const RelativePoints& got, const RelativePoints& want) {
  for (std::size_t i = 0; i < kRoutePointCount; ++i) {
    EXPECT_FLOAT_EQ(got[i][0], want[i][0]) << "point " << i;
    EXPECT_FLOAT_EQ(got[i][1], want[i][1]) << "point " << i;
  }
}

TEST(ObservationBuilder, ValuesAreDividedByTheirScales) {
  const Observation observation = build();
  // Expected values written out by hand from kScales.
  EXPECT_FLOAT_EQ(observation.vx_mm_s, 0.5F);
  EXPECT_FLOAT_EQ(observation.vy_mm_s, -0.25F);
  EXPECT_FLOAT_EQ(observation.tilt_x_deg, 0.2F);
  EXPECT_FLOAT_EQ(observation.tilt_y_deg, -0.4F);
  EXPECT_FLOAT_EQ(observation.target_tilt_x_deg, 0.5F);
  EXPECT_FLOAT_EQ(observation.target_tilt_y_deg, -0.1F);
}

TEST(ObservationBuilder, RoutePointsAreRelativeToTheBall) {
  // (point - ball) / 50 mm
  expect_points(build().target_points_mm, {{{0.2F, 0.0F}, {0.2F, 1.0F}, {1.2F, 1.0F}}});
}

TEST(ObservationBuilder, SameRelativeRouteGivesTheSameObservationAnywhereOnTheMaze) {
  std::vector<BoardPoint> shifted_targets;
  for (const BoardPoint& point : kTargets) {
    shifted_targets.push_back({point.x_mm + 100.0, point.y_mm});
  }
  const Observation shifted = build(ball_at(kBall.x_mm + 100.0, kBall.y_mm), kTilt, shifted_targets);
  expect_points(shifted.target_points_mm, build().target_points_mm);
}

TEST(ObservationBuilder, AShortRouteRepeatsItsLastPoint) {
  for (std::size_t point_count = 1; point_count < kRoutePointCount; ++point_count) {
    SCOPED_TRACE("route of " + std::to_string(point_count) + " points");
    const std::vector<BoardPoint> route(kTargets.begin(), kTargets.begin() + static_cast<std::ptrdiff_t>(point_count));
    const RelativePoints points = build(kBall, kTilt, route).target_points_mm;
    for (std::size_t i = point_count; i < kRoutePointCount; ++i) {
      EXPECT_EQ(points[i], points[point_count - 1]) << "point " << i;
    }
  }
}

TEST(ObservationBuilder, MoreThanThreePointsAreCutToThree) {
  std::vector<BoardPoint> long_route = kTargets;
  long_route.push_back({500.0, 500.0});
  expect_points(build(kBall, kTilt, long_route).target_points_mm, build().target_points_mm);
}

TEST(ObservationBuilder, DefaultScalesAreUsedWithoutAModel) {
  const ObservationBuilder builder;
  const ObservationScales& scales = builder.scales();
  EXPECT_DOUBLE_EQ(scales.velocity_mm_s, kDefaultVelocityScaleMmS);
  EXPECT_DOUBLE_EQ(scales.tilt_deg, kDefaultTiltScaleDeg);
  EXPECT_DOUBLE_EQ(scales.target_offset_mm, kDefaultTargetOffsetScaleMm);
}

TEST(ObservationBuilder, EmptyRouteIsRefused) {
  EXPECT_THROW(build(kBall, kTilt, {}), std::invalid_argument);
}

TEST(ObservationBuilder, NonFiniteInputsAreRefused) {
  msg::VisionBall fast_ball = kBall;
  fast_ball.vx_mm_s = kInf;
  EXPECT_THROW(build(fast_ball), std::invalid_argument);
  EXPECT_THROW(build(ball_at(kNaN, 0.0)), std::invalid_argument);
  EXPECT_THROW(build(kBall, tilt_of(kNaN, 0.0)), std::invalid_argument);
  EXPECT_THROW(build(kBall, kTilt, {{0.0, kInf}}), std::invalid_argument);
  EXPECT_THROW(static_cast<void>(ObservationBuilder(kScales).build(kBall, kTilt, {kNaN, 0.0}, kTargets)),
               std::invalid_argument);
}

TEST(ObservationScales, ScalesMustBePositiveNumbers) {
  EXPECT_THROW(ObservationBuilder(ObservationScales{0.0, 10.0, 50.0}), std::invalid_argument);
  EXPECT_THROW(ObservationBuilder(ObservationScales{100.0, -1.0, 50.0}), std::invalid_argument);
  EXPECT_THROW(ObservationBuilder(ObservationScales{100.0, 10.0, kNaN}), std::invalid_argument);
}

TEST(ObservationScales, FromJsonReadsTheModelScales) {
  const ObservationScales scales =
      ObservationScales::from_json(Json{{"velocity_mm_s", 100.0}, {"tilt_deg", 10.0}, {"target_offset_mm", 50}});
  EXPECT_DOUBLE_EQ(scales.velocity_mm_s, 100.0);
  EXPECT_DOUBLE_EQ(scales.tilt_deg, 10.0);
  EXPECT_DOUBLE_EQ(scales.target_offset_mm, 50.0);
}

TEST(ObservationScales, FromJsonNeedsExactlyTheThreeScales) {
  EXPECT_THROW(ObservationScales::from_json(Json{{"velocity_mm_s", 1.0}}), std::invalid_argument);
  EXPECT_THROW(ObservationScales::from_json(
                   Json{{"velocity_mm_s", 1.0}, {"tilt_deg", 1.0}, {"target_offset_mm", 1.0}, {"extra", 1.0}}),
               std::invalid_argument);
  EXPECT_THROW(ObservationScales::from_json(Json{{"velocity_mm_s", 1.0}, {"tilt_deg", 1.0}, {"offset_mm", 1.0}}),
               std::invalid_argument);
  EXPECT_THROW(ObservationScales::from_json(Json{{"velocity_mm_s", "1"}, {"tilt_deg", 1.0}, {"target_offset_mm", 1.0}}),
               std::invalid_argument);
  EXPECT_THROW(ObservationScales::from_json(Json{{"velocity_mm_s", 0.0}, {"tilt_deg", 1.0}, {"target_offset_mm", 1.0}}),
               std::invalid_argument);
  EXPECT_THROW(ObservationScales::from_json(Json::array({1.0, 1.0, 1.0})), std::invalid_argument);
}

TEST(NetworkInput, ValuesFollowTheOrderOfInputKeys) {
  const Observation observation = build();
  const std::vector<float> input = network_input(observation, kWeightFileInputKeys);
  const std::vector<float> expected{
      observation.target_points_mm[0][0], observation.target_points_mm[0][1], observation.target_points_mm[1][0],
      observation.target_points_mm[1][1], observation.target_points_mm[2][0], observation.target_points_mm[2][1],
      observation.target_tilt_x_deg,     observation.target_tilt_y_deg,     observation.tilt_x_deg,
      observation.tilt_y_deg,            observation.vx_mm_s,               observation.vy_mm_s};
  EXPECT_EQ(input, expected);
}

TEST(NetworkInput, InputKeysMustBeTheSevenObservationKeysEachOnce) {
  const Observation observation = build();
  std::vector<std::string> unknown_key = kWeightFileInputKeys;
  unknown_key.back() = "x_mm";
  EXPECT_THROW(static_cast<void>(network_input(observation, unknown_key)), std::invalid_argument);

  std::vector<std::string> missing_key = kWeightFileInputKeys;
  missing_key.pop_back();
  EXPECT_THROW(static_cast<void>(network_input(observation, missing_key)), std::invalid_argument);

  std::vector<std::string> repeated_key = kWeightFileInputKeys;
  repeated_key.back() = "vx_mm_s";
  EXPECT_THROW(static_cast<void>(network_input(observation, repeated_key)), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::auto_controller
