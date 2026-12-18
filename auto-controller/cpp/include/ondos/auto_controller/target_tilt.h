// A target tilt of the platform, as in control/target_tilt and ai/target_tilt (IF-06).
#pragma once

namespace ondos::auto_controller {

struct TargetTiltDeg {
  double target_tilt_x_deg = 0.0;
  double target_tilt_y_deg = 0.0;
};

}  // namespace ondos::auto_controller
