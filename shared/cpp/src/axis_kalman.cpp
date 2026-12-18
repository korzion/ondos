#include "ondos/axis_kalman.h"

namespace ondos {
namespace {

// STARTING VALUES, to be tuned with the real camera.
constexpr double kMeasurementVarianceMm2 = 1.0 * 1.0;           // one measured ball position: 1 mm standard deviation
constexpr double kInitialVelocityVarianceMm2S2 = 300.0 * 300.0;  // a started axis is at rest, the ball may move

}  // namespace

void AxisKalman::start(double position_mm) {
  position_mm_ = position_mm;
  velocity_mm_s_ = 0.0;
  position_variance_ = kMeasurementVarianceMm2;
  cross_covariance_ = 0.0;
  velocity_variance_ = kInitialVelocityVarianceMm2S2;
}

void AxisKalman::predict(double dt_s, double process_noise_mm2_per_s3) {
  position_mm_ += velocity_mm_s_ * dt_s;
  // Constant velocity with white-noise acceleration: Q = q * [[dt^3 / 3, dt^2 / 2], [dt^2 / 2, dt]].
  const double dt2 = dt_s * dt_s;
  position_variance_ += 2.0 * dt_s * cross_covariance_ + dt2 * velocity_variance_ +
                        process_noise_mm2_per_s3 * dt2 * dt_s / 3.0;
  cross_covariance_ += dt_s * velocity_variance_ + process_noise_mm2_per_s3 * dt2 / 2.0;
  velocity_variance_ += process_noise_mm2_per_s3 * dt_s;
}

void AxisKalman::correct(double measured_mm) {
  const double innovation_variance = position_variance_ + kMeasurementVarianceMm2;
  const double position_gain = position_variance_ / innovation_variance;
  const double velocity_gain = cross_covariance_ / innovation_variance;
  const double innovation_mm = measured_mm - position_mm_;
  position_mm_ += position_gain * innovation_mm;
  velocity_mm_s_ += velocity_gain * innovation_mm;
  // The order matters: each line uses the covariance values of before the correction that are still unchanged.
  velocity_variance_ -= velocity_gain * cross_covariance_;
  cross_covariance_ -= position_gain * cross_covariance_;
  position_variance_ -= position_gain * position_variance_;
}

double AxisKalman::position_mm() const { return position_mm_; }

double AxisKalman::velocity_mm_s() const { return velocity_mm_s_; }

}  // namespace ondos
