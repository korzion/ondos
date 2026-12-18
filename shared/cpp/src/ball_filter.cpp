#include "ondos/ball_filter.h"

#include <cmath>
#include <stdexcept>
#include <string>

namespace ondos {
namespace {

constexpr double kMsPerS = 1000.0;
// Timestamps are rounded (a Unix time has steps of about 0.0002 ms), so a detection that is exactly lost_timeout_ms
// old can look a little younger. With the tolerance the ball is lost in the same frame wherever the clock starts.
constexpr double kTimestampToleranceS = 1e-5;

// ASSUMPTION (#47): C.8 says the filter bridges a gap until lost_timeout_ms. A ball without a detection is predicted
// for this time only and then held, so that the estimate does not run on through the walls.
constexpr double kMaxPredictionMs = 70.0;  // 2 frames at 30 frames per second

// STARTING VALUE, to be tuned with the real camera: how fast the velocity may change unseen, about
// (600 mm/s^2)^2 x one frame.
constexpr double kProcessNoiseMm2PerS3 = 10'000.0;

double positive_number(double value, const char* name) {
  if (!std::isfinite(value) || value <= 0.0) {
    throw std::invalid_argument(std::string(name) + " must be a finite number > 0, got " + std::to_string(value));
  }
  return value;
}

void require_finite_input(const std::optional<BoardPoint>& measured, double t_s) {
  const bool is_finite = std::isfinite(t_s) && (!measured || (std::isfinite(measured->x_mm) &&
                                                             std::isfinite(measured->y_mm)));
  if (!is_finite) {
    throw std::invalid_argument("non-finite ball filter input");
  }
}

}  // namespace

BallFilter::BallFilter(double filter_noise, double lost_timeout_ms)
    : filter_noise_(positive_number(filter_noise, "filter_noise")),
      lost_timeout_ms_(positive_number(lost_timeout_ms, "lost_timeout_ms")) {}

double BallFilter::filter_noise() const { return filter_noise_; }

void BallFilter::set_filter_noise(double filter_noise) {
  filter_noise_ = positive_number(filter_noise, "filter_noise");
}

double BallFilter::lost_timeout_ms() const { return lost_timeout_ms_; }

void BallFilter::set_lost_timeout_ms(double lost_timeout_ms) {
  lost_timeout_ms_ = positive_number(lost_timeout_ms, "lost_timeout_ms");
}

void BallFilter::reset() {
  is_tracking_ = false;
  last_update_s_ = 0.0;
  last_detection_s_ = 0.0;
  // ASSUMPTION: vision/ball gives the last known position for a lost ball, but nothing for a ball that was never
  // seen. The board centre is given, with is_visible = false.
  lost_estimate_ = BallEstimate{};
}

BallEstimate BallFilter::update(std::optional<BoardPoint> measured, double t_s) {
  require_finite_input(measured, t_s);  // before the filter changes

  const auto detection_is_newer_than = [&](double age_ms) {
    return t_s - last_detection_s_ < age_ms / kMsPerS - kTimestampToleranceS;
  };
  // ASSUMPTION: a timestamp before the previous one (a restarted clock or recording) ends the track, because the
  // age of the last detection is not known then.
  const bool track_continues = is_tracking_ && t_s >= last_update_s_ && detection_is_newer_than(lost_timeout_ms_);
  const bool is_predictable = track_continues && detection_is_newer_than(kMaxPredictionMs);
  if (is_predictable) {
    // ASSUMPTION: C.7 gives filter_noise no unit. It scales the process noise, so a higher value trusts the
    // measurements more (faster reaction, less smoothing).
    const double process_noise = filter_noise_ * kProcessNoiseMm2PerS3;
    axis_x_.predict(t_s - last_update_s_, process_noise);
    axis_y_.predict(t_s - last_update_s_, process_noise);
  }
  last_update_s_ = t_s;

  const auto tracked = [&](double vx_mm_s, double vy_mm_s, bool is_predicted) {
    return BallEstimate{axis_x_.position_mm(), axis_y_.position_mm(), vx_mm_s, vy_mm_s, true, is_predicted};
  };

  if (measured) {
    if (is_predictable) {
      axis_x_.correct(measured->x_mm);
      axis_y_.correct(measured->y_mm);
    } else {
      // ASSUMPTION: a detection after the prediction time starts a new track at rest, as after a loss.
      axis_x_.start(measured->x_mm);
      axis_y_.start(measured->y_mm);
      is_tracking_ = true;
    }
    last_detection_s_ = t_s;
    return tracked(axis_x_.velocity_mm_s(), axis_y_.velocity_mm_s(), false);
  }

  if (is_predictable) {
    return tracked(axis_x_.velocity_mm_s(), axis_y_.velocity_mm_s(), true);
  }
  if (track_continues) {
    // ASSUMPTION: vision/ball gives velocity 0 only for is_visible = false. A held ball also gets velocity 0, so
    // that the position and the velocity agree, and is_predicted stays true, because the ball is not lost yet.
    return tracked(0.0, 0.0, true);
  }
  if (is_tracking_) {
    // ASSUMPTION: the "last known position" of a lost ball (vision/ball) is where the ball was predicted and held
    // last, so the position does not jump at the loss. Only a new detection brings a lost ball back, also when
    // lost_timeout_ms is raised meanwhile.
    lost_estimate_ = BallEstimate{axis_x_.position_mm(), axis_y_.position_mm(), 0.0, 0.0, false, false};
    is_tracking_ = false;
  }
  return lost_estimate_;
}

}  // namespace ondos
