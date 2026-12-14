// BallFilter: the ball filter of Vision (C.5 BallTracker), also used by the training environment (IF-08).
// Body: C (PORTING.md section 5).
#pragma once

#include <optional>

#include "ondos/axis_kalman.h"
#include "ondos/board_point.h"

namespace ondos {

// The filtered fields of vision/ball (IF-04) for one frame.
struct BallEstimate {
  double x_mm = 0.0;
  double y_mm = 0.0;
  double vx_mm_s = 0.0;
  double vy_mm_s = 0.0;
  bool is_visible = false;
  bool is_predicted = false;
};

class BallFilter {
 public:
  // Both values must be positive (std::invalid_argument otherwise); C.7 variables.
  BallFilter(double filter_noise, double lost_timeout_ms);

  [[nodiscard]] double filter_noise() const;
  void set_filter_noise(double filter_noise);
  [[nodiscard]] double lost_timeout_ms() const;
  void set_lost_timeout_ms(double lost_timeout_ms);

  // Forget the ball (new game, new training episode); the settings stay.
  void reset();

  // Estimate for the frame taken at t_s; measured is empty when the ball was not detected.
  BallEstimate update(std::optional<BoardPoint> measured, double t_s);

 private:
  double filter_noise_;
  double lost_timeout_ms_;
  AxisKalman axis_x_;
  AxisKalman axis_y_;
  bool is_tracking_ = false;
  double last_update_s_ = 0.0;
  double last_detection_s_ = 0.0;
  BallEstimate lost_estimate_;
};

}  // namespace ondos
