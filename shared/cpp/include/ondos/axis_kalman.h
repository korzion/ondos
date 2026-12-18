// AxisKalman: the Kalman filter of one board axis of the ball, with the states position and velocity.
// Body: C (PORTING.md section 5).
#pragma once

namespace ondos {

class AxisKalman {
 public:
  void start(double position_mm);
  void predict(double dt_s, double process_noise_mm2_per_s3);
  void correct(double measured_mm);

  [[nodiscard]] double position_mm() const;
  [[nodiscard]] double velocity_mm_s() const;

 private:
  double position_mm_ = 0.0;
  double velocity_mm_s_ = 0.0;
  double position_variance_ = 0.0;
  double cross_covariance_ = 0.0;
  double velocity_variance_ = 0.0;
};

}  // namespace ondos
