#include "ondos/auto_controller/observation_scales.h"

#include <array>
#include <cmath>
#include <stdexcept>
#include <string>

namespace ondos::auto_controller {

namespace {

constexpr const char* kVelocityKey = "velocity_mm_s";
constexpr const char* kTiltKey = "tilt_deg";
constexpr const char* kTargetOffsetKey = "target_offset_mm";
constexpr std::array<const char*, 3> kScaleKeys = {kVelocityKey, kTiltKey, kTargetOffsetKey};

void require_positive(double value, const char* name) {
  if (!(std::isfinite(value) && value > 0.0)) {
    throw std::invalid_argument(std::string("observation scale ") + name + " must be a number > 0, got " +
                                std::to_string(value));
  }
}

double scale_from(const Json& scales, const char* name) {
  const auto found = scales.find(name);
  if (found == scales.end() || !found->is_number()) {
    throw std::invalid_argument(std::string("observation scale ") + name + " is missing or not a number");
  }
  return found->get<double>();
}

}  // namespace

void ObservationScales::validate() const {
  require_positive(velocity_mm_s, kVelocityKey);
  require_positive(tilt_deg, kTiltKey);
  require_positive(target_offset_mm, kTargetOffsetKey);
}

ObservationScales ObservationScales::from_json(const Json& scales) {
  if (!scales.is_object() || scales.size() != kScaleKeys.size()) {
    throw std::invalid_argument("observation scales must be exactly velocity_mm_s, tilt_deg and target_offset_mm");
  }
  ObservationScales result;
  result.velocity_mm_s = scale_from(scales, kVelocityKey);
  result.tilt_deg = scale_from(scales, kTiltKey);
  result.target_offset_mm = scale_from(scales, kTargetOffsetKey);
  result.validate();
  return result;
}

}  // namespace ondos::auto_controller
