// The AI's action (design document D.5): the network outputs −1…1 per axis, scaled by max_tilt_deg into a
// target tilt in degrees. Same rule as auto-controller/ai/common/action_scaling.py, which training uses.
#pragma once

#include "ondos/auto_controller/target_tilt.h"

namespace ondos::auto_controller {

// Training uses the full scale; tilt_scale_pct is a runtime setting (D.7).
constexpr double kFullTiltScalePct = 100.0;

// The network output, each value in −1…1.
struct NormalizedAction {
  double x = 0.0;
  double y = 0.0;
};

// Target tilt in degrees: action · max_tilt_deg · tilt_scale_pct / 100, per axis.
// Runtime: AIController action → to_target_tilt_deg(action, max_tilt_deg, tilt_scale_pct) → OutputShaper::shape().
// The result is not clamped: OutputShaper and the platform apply the final bounds.
[[nodiscard]] TargetTiltDeg to_target_tilt_deg(const NormalizedAction& action, double max_tilt_deg,
                                               double tilt_scale_pct);

}  // namespace ondos::auto_controller
