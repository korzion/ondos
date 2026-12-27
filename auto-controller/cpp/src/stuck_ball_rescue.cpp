#include "ondos/auto_controller/stuck_ball_rescue.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace ondos::auto_controller {
namespace {

// STARTING VALUES, chosen in TrainEnv with dents added to the plate; to be tuned on the real platform.
constexpr double kStuckAfterS = 2.0;
constexpr double kStayMm = 6.0;  // on each axis; more than the measurement noise
constexpr double kAtTargetMm = 10.0;  // the ball must stay near its target, so it is not stuck there
constexpr double kMovedMm = 8.0;  // this far from where the shake started, the ball is free
constexpr double kShakeS = 1.4;
// The slowest first: the plate follows a command about 0.2 s later, so in a fast shake it may not reach the full tilt.
constexpr std::array<double, 3> kFrequenciesHz = {1.5, 2.5, 3.3};
constexpr double kShakeTiltDeg = 4.0;  // on each axis
constexpr double kRoutePointReachedMm = 6.0;  // nearer than this, the next route point shows the direction

constexpr double kPi = 3.14159265358979323846;

double distance_mm(const BoardPoint& a, const BoardPoint& b) { return std::hypot(a.x_mm - b.x_mm, a.y_mm - b.y_mm); }

bool is_at_target(const BoardPoint& ball_mm, const std::vector<BoardPoint>& targets) {
  return targets.size() == 1 && distance_mm(ball_mm, targets.front()) < kAtTargetMm;
}

// The first half of each period tilts away from the route, so the ball gets a run-up.
TargetTiltDeg shake_tilt(const TargetTiltDeg& corner, double frequency_hz, double elapsed_s, double max_tilt_deg) {
  const double side = std::sin(2.0 * kPi * frequency_hz * elapsed_s) >= 0.0 ? -1.0 : 1.0;
  const double tilt_deg = side * std::min(kShakeTiltDeg, max_tilt_deg);
  return {corner.target_tilt_x_deg * tilt_deg, corner.target_tilt_y_deg * tilt_deg};
}

}  // namespace

std::optional<TargetTiltDeg> StuckBallRescue::command(const msg::VisionBall& ball,
                                                      const std::vector<BoardPoint>& targets, double timestamp_s,
                                                      double max_tilt_deg) {
  const Sample sample{timestamp_s, {ball.x_mm, ball.y_mm}};
  if (shake_) {
    const double elapsed_s = timestamp_s - shake_->start.timestamp_s;
    // A predicted position moves on its own, so it says nothing about the ball.
    const bool has_moved = !ball.is_predicted && distance_mm(sample.ball_mm, shake_->start.ball_mm) > kMovedMm;
    if (!has_moved && elapsed_s <= kShakeS) {
      return shake_tilt(shake_->corner, shake_->frequency_hz, elapsed_s, max_tilt_deg);
    }
    shake_.reset();
    if (has_moved) {
      shake_count_ = 0;
    }
    return std::nullopt;
  }
  if (ball.is_predicted) {
    return std::nullopt;
  }
  if (is_at_target(sample.ball_mm, targets)) {
    samples_.clear();
    return std::nullopt;
  }
  add_sample(sample);
  if (!has_stayed()) {
    return std::nullopt;
  }
  samples_.clear();
  shake_ = next_shake(sample, targets);
  return shake_tilt(shake_->corner, shake_->frequency_hz, 0.0, max_tilt_deg);
}

void StuckBallRescue::reset() {
  samples_.clear();
  shake_.reset();
  shake_count_ = 0;
}

void StuckBallRescue::add_sample(const Sample& sample) {
  samples_.push_back(sample);
  // The oldest sample is the last one that is at least kStuckAfterS old.
  while (samples_.size() > 1 && sample.timestamp_s - samples_[1].timestamp_s >= kStuckAfterS) {
    samples_.pop_front();
  }
}

bool StuckBallRescue::has_stayed() const {
  if (samples_.back().timestamp_s - samples_.front().timestamp_s < kStuckAfterS) {
    return false;
  }
  const auto by_x = [](const Sample& a, const Sample& b) { return a.ball_mm.x_mm < b.ball_mm.x_mm; };
  const auto by_y = [](const Sample& a, const Sample& b) { return a.ball_mm.y_mm < b.ball_mm.y_mm; };
  const auto [min_x, max_x] = std::minmax_element(samples_.begin(), samples_.end(), by_x);
  const auto [min_y, max_y] = std::minmax_element(samples_.begin(), samples_.end(), by_y);
  return max_x->ball_mm.x_mm - min_x->ball_mm.x_mm <= kStayMm && max_y->ball_mm.y_mm - min_y->ball_mm.y_mm <= kStayMm;
}

StuckBallRescue::Shake StuckBallRescue::next_shake(const Sample& start, const std::vector<BoardPoint>& targets) {
  if (distance_mm(start.ball_mm, last_shake_mm_) > kMovedMm) {
    shake_count_ = 0;  // the controller freed the ball after the last shake, and it is stuck at another place
  }
  last_shake_mm_ = start.ball_mm;
  const bool is_first_point_reached = distance_mm(start.ball_mm, targets.front()) < kRoutePointReachedMm;
  const BoardPoint& next_mm = is_first_point_reached && targets.size() > 1 ? targets[1] : targets.front();
  const double dx_mm = next_mm.x_mm - start.ball_mm.x_mm;
  const double dy_mm = next_mm.y_mm - start.ball_mm.y_mm;
  TargetTiltDeg corner{dx_mm >= 0.0 ? 1.0 : -1.0, dy_mm >= 0.0 ? 1.0 : -1.0};
  if (shake_count_ % 2 == 1) {
    // The other diagonal: turned on the axis that matters less for the route.
    double& turned = std::abs(dx_mm) < std::abs(dy_mm) ? corner.target_tilt_x_deg : corner.target_tilt_y_deg;
    turned = -turned;
  }
  const double frequency_hz = kFrequenciesHz[shake_count_ % kFrequenciesHz.size()];
  ++shake_count_;
  return {start, corner, frequency_hz};
}

}  // namespace ondos::auto_controller
