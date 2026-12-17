// PID Controller of D · Auto Controller (design document D.5, D.7).
//
// Per axis: error = first route point - ball position, and
//   tilt = Kp·error + Ki·∫error·dt − Kd·ball velocity, clamped to ±max_tilt_deg.
// The integral term is limited to ±pid_integral_limit_deg and is not increased
// while the output is saturated (anti-windup).
#pragma once

#include <array>
#include <cstddef>
#include <optional>

#include "ondos/auto_controller/target_tilt.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {

// The live settings of cs/variables/pid (D.7); the field names are the variable names.
struct PidGains {
  double pid_kp_deg_per_mm = 0.0;
  double pid_ki_deg_per_mm_per_s = 0.0;
  double pid_kd_deg_per_mm_s = 0.0;
  double pid_integral_limit_deg = 0.0;
};

// Position-error PID with velocity damping and anti-windup, one instance per game.
class PIDController {
 public:
  PIDController(const PidGains& gains, double max_tilt_deg);

  // One ball sample. target is target_points_mm[0] of the matching plan/route.
  // dt_s is the time since the previous vision/ball sample; empty for the first sample.
  // Throws std::invalid_argument on a non-finite input, before the integral is touched.
  TargetTiltDeg compute(const msg::VisionBall& ball, const BoardPoint& target, std::optional<double> dt_s);

  // Clears the integral (new game, pause, mode change, new maze_id, fault, invalid input).
  void reset();

  // A live change from cs/variables/pid keeps the integral.
  void set_gains(const PidGains& gains);
  [[nodiscard]] const PidGains& gains() const;

  void set_max_tilt_deg(double max_tilt_deg);
  [[nodiscard]] double max_tilt_deg() const;

 private:
  static constexpr std::size_t kAxisCount = 2;

  double compute_axis(std::size_t axis, double error_mm, double velocity_mm_s, double step_s);
  [[nodiscard]] bool is_winding_up(double unclamped_tilt_deg, double integral_change_deg) const;

  PidGains gains_;
  double max_tilt_deg_;
  std::array<double, kAxisCount> integral_term_deg_{};
};

}  // namespace ondos::auto_controller
