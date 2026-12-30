#include "ondos/auto_controller/resting_ball_push.h"

#include <gtest/gtest.h>

#include <vector>

#include "ondos/auto_controller/target_tilt.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {
namespace {

constexpr double kFrameS = 0.03;
constexpr double kLimitDeg = 6.0;
constexpr double kToleranceDeg = 1e-9;
const BoardPoint kBallMm{10.0, -20.0};
const std::vector<BoardPoint> kRoute = {{35.0, -20.0}, {60.0, -20.0}};
const TargetTiltDeg kGentle{2.0, -1.0};  // more on x than on y

class RestingBall : public ::testing::Test {
 protected:
  TargetTiltDeg send(double vx_mm_s = 0.0, const TargetTiltDeg& command = kGentle, double vy_mm_s = 0.0) {
    msg::VisionBall ball;
    ball.x_mm = kBallMm.x_mm;
    ball.y_mm = kBallMm.y_mm;
    ball.vx_mm_s = vx_mm_s;
    ball.vy_mm_s = vy_mm_s;
    ball.is_visible = true;
    const TargetTiltDeg tilt = push_.apply(command, ball, route_, time_s_, kLimitDeg);
    time_s_ += kFrameS;
    return tilt;
  }

  // The tilt after the ball has rested for this long.
  TargetTiltDeg rest(double duration_s, const TargetTiltDeg& command = kGentle) {
    const double end_s = time_s_ + duration_s;
    TargetTiltDeg tilt = send(0.0, command);
    while (time_s_ <= end_s) {
      tilt = send(0.0, command);
    }
    return tilt;
  }

  RestingBallPush push_;
  std::vector<BoardPoint> route_ = kRoute;
  double time_s_ = 100.0;
};

void expect_tilt(const TargetTiltDeg& tilt, double x_deg, double y_deg) {
  EXPECT_NEAR(tilt.target_tilt_x_deg, x_deg, kToleranceDeg);
  EXPECT_NEAR(tilt.target_tilt_y_deg, y_deg, kToleranceDeg);
}

TEST_F(RestingBall, TheCommandStaysTheSameAtFirst) {
  for (int frame = 0; frame < 4; ++frame) {  // up to 0.09 s of rest
    expect_tilt(send(), 2.0, -1.0);
  }
}

TEST_F(RestingBall, TheTiltGrowsInTheDirectionOfTheCommand) {
  double before_deg = 0.0;
  for (int frame = 0; frame < 9; ++frame) {
    const TargetTiltDeg tilt = send();
    EXPECT_NEAR(tilt.target_tilt_y_deg, -tilt.target_tilt_x_deg / 2.0, kToleranceDeg) << frame;
    EXPECT_GE(tilt.target_tilt_x_deg, before_deg) << frame;
    before_deg = tilt.target_tilt_x_deg;
  }
  // 0.24 s of rest: 0.12 s of growing at 12 deg/s.
  EXPECT_NEAR(before_deg, 2.0 + 1.44, 1e-6);
}

TEST_F(RestingBall, TheLargerAxisStopsAtTheLimit) {
  expect_tilt(rest(5.0), 6.0, -3.0);
  expect_tilt(rest(5.0, {-0.5, 2.5}), -1.2, 6.0);
}

TEST_F(RestingBall, ACommandAtTheLimitIsNotChanged) { expect_tilt(rest(5.0, {6.0, 3.0}), 6.0, 3.0); }

TEST_F(RestingBall, NeverMakesACommandSmaller) {
  // The operator can lower the limit while the last command is still above it.
  expect_tilt(rest(5.0, {8.0, 4.0}), 8.0, 4.0);
}

TEST_F(RestingBall, ALevelPlateHasNoDirection) { expect_tilt(rest(5.0, {0.0, 0.0}), 0.0, 0.0); }

TEST_F(RestingBall, AMovingBallGetsTheCommandAndStartsTheTimeAgain) {
  rest(5.0);
  expect_tilt(send(20.0), 2.0, -1.0);
  expect_tilt(send(), 2.0, -1.0);
}

TEST_F(RestingBall, ABallThatMovesOnlyAlongYIsMoving) {
  rest(5.0);
  expect_tilt(send(0.0, kGentle, 20.0), 2.0, -1.0);
}

TEST_F(RestingBall, ASlowBallIsMovingAboveTwelveMillimetresPerSecond) {
  for (int frame = 0; frame < 100; ++frame) {
    expect_tilt(send(12.1), 2.0, -1.0);
  }
  for (int frame = 0; frame < 100; ++frame) {
    send(11.9);
  }
  expect_tilt(send(11.9), 6.0, -3.0);
}

TEST_F(RestingBall, LeavesTheBallOnItsTargetAlone) {
  route_ = {{kBallMm.x_mm + 6.9, kBallMm.y_mm}};
  expect_tilt(rest(5.0), 2.0, -1.0);
  route_ = {{kBallMm.x_mm + 7.1, kBallMm.y_mm}};  // the last route point, but the ball is not on the exit yet
  expect_tilt(rest(5.0), 6.0, -3.0);
}

TEST_F(RestingBall, APassedRoutePointIsNotTheTarget) {
  route_ = {kBallMm, {kBallMm.x_mm + 25.0, kBallMm.y_mm}};
  expect_tilt(rest(5.0), 6.0, -3.0);
}

TEST_F(RestingBall, ResetStartsTheTimeAgain) {
  rest(5.0);
  push_.reset();
  expect_tilt(send(), 2.0, -1.0);
}

}  // namespace
}  // namespace ondos::auto_controller
