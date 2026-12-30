#include "ondos/auto_controller/resting_ball_push.h"

#include <algorithm>
#include <cmath>

namespace ondos::auto_controller {
namespace {

// STARTING VALUES, chosen in TrainEnv with the play and the friction of the recordings; to be tuned on the platform.
constexpr double kRestSpeedMmS = 12.0;  // above the measured speed of a ball that lies still
constexpr double kAtTargetMm = 7.0;     // inside the exit marker (exit_radius_mm 7.5): the ball must stay there
constexpr double kPushAfterS = 0.12;    // a rolling ball that turns round is slow for a moment
constexpr double kPushDegPerS = 12.0;

bool is_at_target(const msg::VisionBall& ball, const std::vector<BoardPoint>& targets) {
  return targets.size() == 1 &&
         std::hypot(targets.front().x_mm - ball.x_mm, targets.front().y_mm - ball.y_mm) < kAtTargetMm;
}

}  // namespace

TargetTiltDeg RestingBallPush::apply(const TargetTiltDeg& command, const msg::VisionBall& ball,
                                     const std::vector<BoardPoint>& targets, double timestamp_s, double limit_deg) {
  if (std::hypot(ball.vx_mm_s, ball.vy_mm_s) >= kRestSpeedMmS || is_at_target(ball, targets)) {
    reset();
    return command;
  }
  if (!resting_since_s_) {
    resting_since_s_ = timestamp_s;
  }
  const double pushed_s = timestamp_s - *resting_since_s_ - kPushAfterS;
  const double largest_deg = std::max(std::abs(command.target_tilt_x_deg), std::abs(command.target_tilt_y_deg));
  if (pushed_s <= 0.0 || largest_deg <= 0.0 || largest_deg >= limit_deg) {
    return command;
  }
  const double factor = std::min(largest_deg + kPushDegPerS * pushed_s, limit_deg) / largest_deg;
  return {command.target_tilt_x_deg * factor, command.target_tilt_y_deg * factor};
}

void RestingBallPush::reset() { resting_since_s_.reset(); }

}  // namespace ondos::auto_controller
