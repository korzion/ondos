#include "ondos/auto_controller/tilt_actuator.h"

#include <algorithm>
#include <cstddef>

namespace ondos::auto_controller {

TiltActuator::TiltActuator(double max_tilt_speed_deg_s, double latency_s)
    : max_tilt_speed_deg_s_(max_tilt_speed_deg_s), latency_s_(latency_s) {}

void TiltActuator::command(double now_s, const std::array<double, 2>& target_tilt_deg) {
  pending_.emplace_back(now_s + latency_s_, target_tilt_deg);
}

void TiltActuator::advance(double now_s, double dt_s) {
  take_arrived_commands(now_s);
  const double largest_change_deg = max_tilt_speed_deg_s_ * dt_s;
  for (std::size_t axis = 0; axis < tilt_deg_.size(); ++axis) {
    // The same order as numpy's clip: first the lower limit, then the upper one.
    const double change_deg =
        std::min(std::max(target_deg_[axis] - tilt_deg_[axis], -largest_change_deg), largest_change_deg);
    tilt_deg_[axis] = tilt_deg_[axis] + change_deg;
  }
}

void TiltActuator::take_arrived_commands(double now_s) {
  while (!pending_.empty() && pending_.front().first <= now_s) {
    target_deg_ = pending_.front().second;
    pending_.pop_front();
  }
}

}  // namespace ondos::auto_controller
