// BallState (C.5): one ball sample, as BallTracker gives it to the other parts of Vision.
#pragma once

#include <optional>

namespace ondos::vision {

// Filtered ball position and speed in the board frame, with the unfiltered measurement of the frame.
struct BallState {
  double x_mm = 0.0;
  double y_mm = 0.0;
  double vx_mm_s = 0.0;
  double vy_mm_s = 0.0;
  bool is_visible = false;
  bool is_predicted = false;
  std::optional<double> meas_x_mm;  // empty when the ball was not detected in this frame
  std::optional<double> meas_y_mm;
};

}  // namespace ondos::vision
