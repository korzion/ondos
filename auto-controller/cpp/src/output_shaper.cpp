#include "ondos/auto_controller/output_shaper.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>
#include <string>

#include "bounds.h"

namespace ondos::auto_controller {

namespace {

constexpr double kNoSmoothingPct = 0.0;
constexpr double kPercentFullScale = 100.0;
constexpr double kMinMaxTiltDeg = 0.0;

void require_finite_action(const TargetTiltDeg& action) {
  if (!std::isfinite(action.target_tilt_x_deg) || !std::isfinite(action.target_tilt_y_deg)) {
    throw std::invalid_argument("non-finite action (" + std::to_string(action.target_tilt_x_deg) + ", " +
                                std::to_string(action.target_tilt_y_deg) + ")");
  }
}

double checked_max_tilt_deg(const OutputLimits& limits) {
  if (!limits.max_tilt_deg) {
    throw std::invalid_argument("max_tilt_deg is required");
  }
  const double max_tilt_deg = *limits.max_tilt_deg;
  if (!(std::isfinite(max_tilt_deg) && max_tilt_deg >= kMinMaxTiltDeg)) {
    throw std::invalid_argument("max_tilt_deg must be a finite number >= 0, got " + std::to_string(max_tilt_deg));
  }
  return max_tilt_deg;
}

// Above 100 the output would move away from the action, below 0 it would overshoot it.
double checked_smoothing_pct(const OutputLimits& limits) {
  const double smoothing_pct = limits.action_smoothing_pct.value_or(kNoSmoothingPct);
  if (!std::isfinite(smoothing_pct)) {
    throw std::invalid_argument("non-finite action_smoothing_pct");
  }
  return std::clamp(smoothing_pct, kNoSmoothingPct, kPercentFullScale);
}

}  // namespace

TargetTiltDeg OutputShaper::shape(const TargetTiltDeg& action, const OutputLimits& limits) {
  require_finite_action(action);
  const double max_tilt_deg = checked_max_tilt_deg(limits);
  const double smoothing_fraction = checked_smoothing_pct(limits) / kPercentFullScale;
  const TargetTiltDeg smoothed = smooth(action, smoothing_fraction);
  TargetTiltDeg bounded;
  bounded.target_tilt_x_deg = clamp_symmetric(smoothed.target_tilt_x_deg, max_tilt_deg);
  bounded.target_tilt_y_deg = clamp_symmetric(smoothed.target_tilt_y_deg, max_tilt_deg);
  previous_tilt_deg_ = bounded;
  return bounded;
}

void OutputShaper::reset() { previous_tilt_deg_.reset(); }

TargetTiltDeg OutputShaper::smooth(const TargetTiltDeg& action, double smoothing_fraction) const {
  if (!previous_tilt_deg_) {
    return action;
  }
  const double new_fraction = 1.0 - smoothing_fraction;
  TargetTiltDeg smoothed;
  smoothed.target_tilt_x_deg =
      previous_tilt_deg_->target_tilt_x_deg * smoothing_fraction + action.target_tilt_x_deg * new_fraction;
  smoothed.target_tilt_y_deg =
      previous_tilt_deg_->target_tilt_y_deg * smoothing_fraction + action.target_tilt_y_deg * new_fraction;
  return smoothed;
}

}  // namespace ondos::auto_controller
