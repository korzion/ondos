#include "ondos/auto_controller/stuck_ball_rescue.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <optional>
#include <vector>

#include "ondos/auto_controller/target_tilt.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {
namespace {

constexpr double kFrameS = 0.025;
constexpr double kMaxTiltDeg = 10.0;
constexpr double kShakeTiltDeg = 4.0;
const BoardPoint kStuckMm{10.0, -20.0};
const std::vector<BoardPoint> kRoute = {{35.0, -21.0}, {60.0, -21.0}};  // mostly +x, a little -y

// Sends ball samples with the time between two frames, and counts from the first one.
class StuckBall : public ::testing::Test {
 protected:
  std::optional<TargetTiltDeg> send(const BoardPoint& ball_mm, bool is_predicted = false) {
    msg::VisionBall ball;
    ball.x_mm = ball_mm.x_mm;
    ball.y_mm = ball_mm.y_mm;
    ball.is_visible = true;
    ball.is_predicted = is_predicted;
    const std::optional<TargetTiltDeg> tilt = rescue_.command(ball, route_, time_s_, max_tilt_deg_);
    time_s_ += kFrameS;
    return tilt;
  }

  // Keeps the ball at a place until the first tilt of a shake.
  TargetTiltDeg wait_for_shake(const BoardPoint& ball_mm = kStuckMm) {
    for (int frame = 0; frame < 400; ++frame) {
      if (const std::optional<TargetTiltDeg> tilt = send(ball_mm)) {
        return *tilt;
      }
    }
    ADD_FAILURE() << "no shake in 10 s";
    return {};
  }

  // How often the tilt changes sides until the shake ends.
  int side_changes(TargetTiltDeg tilt) {
    int changes = 0;
    while (const std::optional<TargetTiltDeg> next = send(kStuckMm)) {
      changes += next->target_tilt_x_deg != tilt.target_tilt_x_deg ? 1 : 0;
      tilt = *next;
    }
    return changes;
  }

  StuckBallRescue rescue_;
  std::vector<BoardPoint> route_ = kRoute;
  double time_s_ = 0.0;
  double max_tilt_deg_ = kMaxTiltDeg;
};

void expect_tilt(const TargetTiltDeg& tilt, double x_deg, double y_deg) {
  EXPECT_DOUBLE_EQ(tilt.target_tilt_x_deg, x_deg);
  EXPECT_DOUBLE_EQ(tilt.target_tilt_y_deg, y_deg);
}

TEST_F(StuckBall, ShakesAfterTwoSecondsFirstAwayFromTheRoute) {
  const TargetTiltDeg tilt = wait_for_shake();
  EXPECT_NEAR(time_s_ - kFrameS, 2.0, kFrameS);
  expect_tilt(tilt, -kShakeTiltDeg, kShakeTiltDeg);
  EXPECT_TRUE(rescue_.is_shaking());
}

TEST_F(StuckBall, TiltsFromCornerToCornerAndThenLetsTheControllerTry) {
  const int changes = side_changes(wait_for_shake());
  EXPECT_NEAR(time_s_ - kFrameS, 2.0 + 1.4, 3 * kFrameS);
  EXPECT_EQ(changes, 6);  // 2.5 Hz for 1.4 s: 3.5 periods with two sides each
  EXPECT_FALSE(rescue_.is_shaking());
  EXPECT_FALSE(send(kStuckMm).has_value());
}

TEST_F(StuckBall, ABallThatStaysWithinSixMillimetresIsStuck) {
  const auto shakes_with_noise = [&](double noise_mm) {
    rescue_.reset();
    for (int frame = 0; frame < 200; ++frame) {
      const double side = frame % 2 == 0 ? 1.0 : -1.0;
      if (send({kStuckMm.x_mm + side * noise_mm, kStuckMm.y_mm - side * noise_mm})) {
        return true;
      }
    }
    return false;
  };
  EXPECT_TRUE(shakes_with_noise(2.9));
  EXPECT_FALSE(shakes_with_noise(3.1));
}

TEST_F(StuckBall, LeavesASlowBallAlone) {
  const std::vector<BoardPoint> directions = {{1.0, 0.0}, {-1.0, 0.0}, {0.0, 1.0}, {0.0, -1.0}};
  for (const BoardPoint& direction : directions) {
    rescue_.reset();
    for (int frame = 0; frame < 400; ++frame) {
      const double rolled_mm = 4.0 * frame * kFrameS;  // 8 mm in 2 s
      EXPECT_FALSE(
          send({kStuckMm.x_mm + direction.x_mm * rolled_mm, kStuckMm.y_mm + direction.y_mm * rolled_mm}).has_value())
          << direction.x_mm << ", " << direction.y_mm << ", frame " << frame;
    }
  }
}

TEST_F(StuckBall, LeavesTheBallAtItsTargetAlone) {
  route_ = {{kStuckMm.x_mm + 9.0, kStuckMm.y_mm}};
  for (int frame = 0; frame < 200; ++frame) {
    EXPECT_FALSE(send(kStuckMm).has_value()) << frame;
  }
  route_ = {{kStuckMm.x_mm + 11.0, kStuckMm.y_mm}};  // the last route point, but too far to count as reached
  wait_for_shake();
}

TEST_F(StuckBall, TheTimeStartsAgainAfterTheTarget) {
  for (int frame = 0; frame < 70; ++frame) {  // 1.75 s
    EXPECT_FALSE(send(kStuckMm).has_value());
  }
  route_ = {kStuckMm};
  EXPECT_FALSE(send(kStuckMm).has_value());
  route_ = kRoute;  // the operator selected another target
  const double start_s = time_s_;
  wait_for_shake();
  EXPECT_NEAR(time_s_ - kFrameS - start_s, 2.0, kFrameS);
}

TEST_F(StuckBall, StopsWhenTheBallHasMoved) {
  wait_for_shake();
  EXPECT_TRUE(send({kStuckMm.x_mm + 7.0, kStuckMm.y_mm}).has_value());
  EXPECT_FALSE(send({kStuckMm.x_mm + 9.0, kStuckMm.y_mm}).has_value());
  EXPECT_FALSE(rescue_.is_shaking());
}

TEST_F(StuckBall, TriesTheOtherDiagonalAndAnotherFrequencyNext) {
  const int first_changes = side_changes(wait_for_shake());
  const TargetTiltDeg second = wait_for_shake();
  expect_tilt(second, -kShakeTiltDeg, -kShakeTiltDeg);
  const int second_changes = side_changes(second);
  EXPECT_GT(second_changes, first_changes);  // 3.3 Hz
  const TargetTiltDeg third = wait_for_shake();
  expect_tilt(third, -kShakeTiltDeg, kShakeTiltDeg);
  EXPECT_LT(side_changes(third), first_changes);  // 1.5 Hz
}

TEST_F(StuckBall, StartsWithTheFirstShakeAgainAfterTheBallMoved) {
  wait_for_shake();
  send({kStuckMm.x_mm + 9.0, kStuckMm.y_mm});
  expect_tilt(wait_for_shake(), -kShakeTiltDeg, kShakeTiltDeg);
}

TEST_F(StuckBall, StartsWithTheFirstShakeAtAnotherPlace) {
  side_changes(wait_for_shake());  // without success; then the controller frees the ball
  expect_tilt(wait_for_shake({kStuckMm.x_mm + 15.0, kStuckMm.y_mm}), -kShakeTiltDeg, kShakeTiltDeg);
}

TEST_F(StuckBall, KeepsTheTiltLimitOfThePlatform) {
  max_tilt_deg_ = 3.0;
  expect_tilt(wait_for_shake(), -3.0, 3.0);
}

TEST_F(StuckBall, UsesTheNextRoutePointWhenTheFirstIsReached) {
  route_ = {{kStuckMm.x_mm + 1.0, kStuckMm.y_mm + 1.0}, {kStuckMm.x_mm - 25.0, kStuckMm.y_mm - 5.0}};
  expect_tilt(wait_for_shake(), kShakeTiltDeg, kShakeTiltDeg);
}

TEST_F(StuckBall, PredictedPositionsSayNothingAboutTheBall) {
  for (int frame = 0; frame < 200; ++frame) {
    EXPECT_FALSE(send(kStuckMm, /*is_predicted=*/true).has_value()) << frame;
  }
  wait_for_shake();
  EXPECT_TRUE(send({kStuckMm.x_mm + 30.0, kStuckMm.y_mm}, /*is_predicted=*/true).has_value());
}

TEST_F(StuckBall, ResetStopsTheShakeAndStartsTheTimeAgain) {
  wait_for_shake();
  rescue_.reset();
  EXPECT_FALSE(rescue_.is_shaking());
  const double start_s = time_s_;
  expect_tilt(wait_for_shake(), -kShakeTiltDeg, kShakeTiltDeg);
  EXPECT_NEAR(time_s_ - kFrameS - start_s, 2.0, kFrameS);
}

TEST_F(StuckBall, ResetForgetsTheSamplesBefore) {
  for (int frame = 0; frame < 70; ++frame) {  // 1.75 s
    EXPECT_FALSE(send(kStuckMm).has_value());
  }
  rescue_.reset();
  const double start_s = time_s_;
  wait_for_shake();
  EXPECT_NEAR(time_s_ - kFrameS - start_s, 2.0, kFrameS);
}

}  // namespace
}  // namespace ondos::auto_controller
