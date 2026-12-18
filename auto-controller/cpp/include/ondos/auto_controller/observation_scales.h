// ObservationScales of D · Auto Controller (design document D.5): what each observation value is divided by,
// so the network sees values near ±1. The scales are saved in the model's JSON (<model_version>.json,
// "observation_scales"), so training and the AI Controller divide by the same numbers.
#pragma once

#include "ondos/json.h"

namespace ondos::auto_controller {

// STARTING VALUES, to be tuned with the first trained models.
constexpr double kDefaultVelocityScaleMmS = 500.0;     // a fast ball on the plate
constexpr double kDefaultTiltScaleDeg = 15.0;          // above any max_tilt_deg the platform allows
constexpr double kDefaultTargetOffsetScaleMm = 100.0;  // a few cells between the ball and its route points

// Divisors of the observation values, by kind of value.
struct ObservationScales {
  double velocity_mm_s = kDefaultVelocityScaleMmS;
  double tilt_deg = kDefaultTiltScaleDeg;
  double target_offset_mm = kDefaultTargetOffsetScaleMm;

  // Throws std::invalid_argument unless every scale is a finite number > 0.
  void validate() const;

  // The "observation_scales" object of a model's JSON: exactly the three scales, each a finite number > 0.
  // Throws std::invalid_argument otherwise.
  static ObservationScales from_json(const Json& scales);
};

}  // namespace ondos::auto_controller
