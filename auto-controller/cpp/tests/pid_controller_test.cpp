// Unit tests of PIDController (ported from auto-controller/tests/test_pid_controller.py).
// The formula itself is checked by D-T5 and by the comparison test.
#include "ondos/auto_controller/pid_controller.h"

#include <gtest/gtest.h>

#include <limits>
#include <stdexcept>
#include <string>

namespace ondos::auto_controller {
namespace {

constexpr PidGains kGains{0.1, 0.05, 0.02, 2.0};
constexpr double kMaxTiltDeg = 5.0;
constexpr BoardPoint kTargetMm{10.0, -10.0};
constexpr double kStepS = 0.05;
constexpr double kNaN = std::numeric_limits<double>::quiet_NaN();
constexpr double kInf = std::numeric_limits<double>::infinity();

msg::VisionBall ball_at_rest() { return msg::VisionBall{}; }

// The message of the std::invalid_argument that compute throws, or "" if it does not throw.
std::string refusal(const msg::VisionBall& ball, const BoardPoint& target, std::optional<double> dt_s) {
  try {
    PIDController(kGains, kMaxTiltDeg).compute(ball, target, dt_s);
  } catch (const std::invalid_argument& error) {
    return error.what();
  }
  return {};
}

TEST(PIDController, NonFiniteBallIsRefused) {
  for (const double bad_value : {kNaN, kInf}) {
    msg::VisionBall ball = ball_at_rest();
    ball.x_mm = bad_value;
    EXPECT_NE(refusal(ball, kTargetMm, kStepS).find("x_mm"), std::string::npos);
    ball = ball_at_rest();
    ball.y_mm = bad_value;
    EXPECT_NE(refusal(ball, kTargetMm, kStepS).find("y_mm"), std::string::npos);
    ball = ball_at_rest();
    ball.vx_mm_s = bad_value;
    EXPECT_NE(refusal(ball, kTargetMm, kStepS).find("vx_mm_s"), std::string::npos);
    ball = ball_at_rest();
    ball.vy_mm_s = bad_value;
    EXPECT_NE(refusal(ball, kTargetMm, kStepS).find("vy_mm_s"), std::string::npos);
  }
}

TEST(PIDController, NonFiniteTargetIsRefused) {
  EXPECT_NE(refusal(ball_at_rest(), BoardPoint{kNaN, 0.0}, kStepS).find("target_x_mm"), std::string::npos);
}

TEST(PIDController, NonFiniteDtIsRefused) {
  EXPECT_NE(refusal(ball_at_rest(), kTargetMm, kNaN).find("dt_s"), std::string::npos);
}

TEST(PIDController, RefusedInputDoesNotTouchTheIntegral) {
  PIDController controller(kGains, kMaxTiltDeg);
  const TargetTiltDeg first = controller.compute(ball_at_rest(), kTargetMm, std::nullopt);
  EXPECT_DOUBLE_EQ(first.target_tilt_x_deg, 1.0);
  EXPECT_DOUBLE_EQ(first.target_tilt_y_deg, -1.0);

  msg::VisionBall bad_ball = ball_at_rest();
  bad_ball.x_mm = kNaN;
  EXPECT_THROW(controller.compute(bad_ball, kTargetMm, kStepS), std::invalid_argument);

  // One integral step only: 1.0 + 0.05·10·0.05 = 1.025
  const TargetTiltDeg next = controller.compute(ball_at_rest(), kTargetMm, kStepS);
  EXPECT_DOUBLE_EQ(next.target_tilt_x_deg, 1.025);
  EXPECT_DOUBLE_EQ(next.target_tilt_y_deg, -1.025);
}

}  // namespace
}  // namespace ondos::auto_controller
