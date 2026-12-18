#include "ondos/auto_controller/action_scaling.h"

namespace ondos::auto_controller {

namespace {

constexpr double kPercent = 100.0;

}  // namespace

TargetTiltDeg to_target_tilt_deg(const NormalizedAction& action, double max_tilt_deg, double tilt_scale_pct) {
  // ASSUMPTION (#64): D.5 lists AIController as "compute a normalized action", but also says act() returns
  // target_tilt_*. The network gives −1…1 (it has no max_tilt_deg) and this function does the scaling.
  // The scale is computed first, as in Python, so both give the same last digit.
  const double scale_deg = max_tilt_deg * tilt_scale_pct / kPercent;
  return TargetTiltDeg{action.x * scale_deg, action.y * scale_deg};
}

}  // namespace ondos::auto_controller
