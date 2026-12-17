// Output Shaper of D · Auto Controller (design document D.5, D.7).
//
// Applies the output bounds (±max_tilt_deg) and, when configured, smoothing
// (action_smoothing_pct) to a target tilt.
#pragma once

#include <optional>

#include "ondos/auto_controller/target_tilt.h"

namespace ondos::auto_controller {

struct OutputLimits {
  // platform/variables_spec. Required: shape() refuses limits without it, as the Python class does.
  std::optional<double> max_tilt_deg;
  // ai/variables_spec; D.7: AI output only. Left empty for the PID Controller, which is never smoothed.
  std::optional<double> action_smoothing_pct;
};

// Bounds and optionally smooths consecutive actions of one controller.
class OutputShaper {
 public:
  // Returns the bounded (and smoothed) action.
  // Smoothing: new = previous·s + action·(1 − s), s = action_smoothing_pct / 100,
  // with action_smoothing_pct limited to 0…100. The first action after a reset is not smoothed.
  // Throws std::invalid_argument on a non-finite action or setting, or a missing or negative max_tilt_deg;
  // the previous output is then kept.
  TargetTiltDeg shape(const TargetTiltDeg& action, const OutputLimits& limits);

  // Forgets the previous action, so the next one is not smoothed towards it.
  void reset();

 private:
  [[nodiscard]] TargetTiltDeg smooth(const TargetTiltDeg& action, double smoothing_fraction) const;

  std::optional<TargetTiltDeg> previous_tilt_deg_;
};

}  // namespace ondos::auto_controller
