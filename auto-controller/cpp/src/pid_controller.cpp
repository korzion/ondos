#include "ondos/auto_controller/pid_controller.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "bounds.h"
#include "ondos/generated/topics.h"

namespace ondos::auto_controller {

namespace {

constexpr std::size_t kAxisX = 0;
constexpr std::size_t kAxisY = 1;
constexpr double kMsPerS = 1000.0;

// Without a previous ball sample there is no time step, so the integral is not advanced.
constexpr double kNoIntegrationStepS = 0.0;
// A time step longer than the largest allowed input age means samples were missed;
// integrating over the whole gap would add a large, unearned integral jump.
constexpr double kMaxIntegrationStepS = constants::kControllerInputMaxAgeMs / kMsPerS;

// A NaN would saturate the output and fill the integral, which then stays wrong after the input recovers.
void require_finite_inputs(const msg::VisionBall& ball, const BoardPoint& target, std::optional<double> dt_s) {
  std::vector<std::pair<const char*, double>> inputs = {
      {"x_mm", ball.x_mm},           {"y_mm", ball.y_mm},
      {"vx_mm_s", ball.vx_mm_s},     {"vy_mm_s", ball.vy_mm_s},
      {"target_x_mm", target.x_mm},  {"target_y_mm", target.y_mm}};
  if (dt_s) {
    inputs.emplace_back("dt_s", *dt_s);
  }
  std::string non_finite_names;
  for (const auto& [name, value] : inputs) {
    if (!std::isfinite(value)) {
      non_finite_names += non_finite_names.empty() ? name : std::string(", ") + name;
    }
  }
  if (!non_finite_names.empty()) {
    throw std::invalid_argument("non-finite PID input: " + non_finite_names);
  }
}

double integration_step_s(std::optional<double> dt_s) {
  if (!dt_s || *dt_s <= 0.0) {
    return kNoIntegrationStepS;
  }
  return std::min(*dt_s, kMaxIntegrationStepS);
}

}  // namespace

PIDController::PIDController(const PidGains& gains, double max_tilt_deg) : gains_(gains), max_tilt_deg_(max_tilt_deg) {}

TargetTiltDeg PIDController::compute(const msg::VisionBall& ball, const BoardPoint& target,
                                    std::optional<double> dt_s) {
  require_finite_inputs(ball, target, dt_s);
  const double step_s = integration_step_s(dt_s);
  TargetTiltDeg tilt;
  tilt.target_tilt_x_deg = compute_axis(kAxisX, target.x_mm - ball.x_mm, ball.vx_mm_s, step_s);
  tilt.target_tilt_y_deg = compute_axis(kAxisY, target.y_mm - ball.y_mm, ball.vy_mm_s, step_s);
  return tilt;
}

void PIDController::reset() { integral_term_deg_ = {}; }

void PIDController::set_gains(const PidGains& gains) { gains_ = gains; }

const PidGains& PIDController::gains() const { return gains_; }

void PIDController::set_max_tilt_deg(double max_tilt_deg) { max_tilt_deg_ = max_tilt_deg; }

double PIDController::max_tilt_deg() const { return max_tilt_deg_; }

double PIDController::compute_axis(std::size_t axis, double error_mm, double velocity_mm_s, double step_s) {
  const double proportional_deg = gains_.pid_kp_deg_per_mm * error_mm;
  const double damping_deg = -gains_.pid_kd_deg_per_mm_s * velocity_mm_s;
  const double held_integral_deg = integral_term_deg_[axis];
  const double candidate_integral_deg = clamp_symmetric(
      held_integral_deg + gains_.pid_ki_deg_per_mm_per_s * error_mm * step_s, gains_.pid_integral_limit_deg);

  const double unclamped_tilt_deg = proportional_deg + candidate_integral_deg + damping_deg;
  const double integral_change_deg = candidate_integral_deg - held_integral_deg;
  if (!is_winding_up(unclamped_tilt_deg, integral_change_deg)) {
    integral_term_deg_[axis] = candidate_integral_deg;
  }

  const double tilt_deg = proportional_deg + integral_term_deg_[axis] + damping_deg;
  return clamp_symmetric(tilt_deg, max_tilt_deg_);
}

// True when the output is saturated and the integral step pushes further into saturation.
bool PIDController::is_winding_up(double unclamped_tilt_deg, double integral_change_deg) const {
  const bool is_saturated = std::abs(unclamped_tilt_deg) > max_tilt_deg_;
  return is_saturated && integral_change_deg * unclamped_tilt_deg > 0.0;
}

}  // namespace ondos::auto_controller
