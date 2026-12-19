// TiltActuator: the plate follows the commanded tilt like the real platform (IF-08).
//
// A command takes effect latency_s after it was sent, and the plate then turns towards it at most
// max_tilt_speed_deg_s. latency is the camera + Vision + bus + serial delay; the motor's own time is modelled by the
// speed limit (IF-06, Delay budget).
#pragma once

#include <array>
#include <deque>
#include <utility>

namespace ondos::auto_controller {

// Plate tilt {x, y} in deg, following the commands after the delay and within the speed limit.
class TiltActuator {
 public:
  TiltActuator(double max_tilt_speed_deg_s, double latency_s);

  // A new target tilt, sent at now_s.
  void command(double now_s, const std::array<double, 2>& target_tilt_deg);
  // Move the plate for dt_s; now_s is the time at the end of this interval.
  void advance(double now_s, double dt_s);

  // Where the plate is now, after the delay and the speed limit.
  [[nodiscard]] const std::array<double, 2>& tilt_deg() const { return tilt_deg_; }

 private:
  // Commands whose delay has passed reach the platform; the newest of them is the target.
  void take_arrived_commands(double now_s);

  double max_tilt_speed_deg_s_;
  double latency_s_;
  std::deque<std::pair<double, std::array<double, 2>>> pending_;  // {time it takes effect, target}
  std::array<double, 2> target_deg_{};  // the latest command that has arrived
  std::array<double, 2> tilt_deg_{};
};

}  // namespace ondos::auto_controller
