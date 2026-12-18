#include "ondos/auto_controller/observation_builder.h"

#include <algorithm>
#include <cmath>
#include <set>
#include <stdexcept>
#include <string>

namespace ondos::auto_controller {

namespace {

// The observation keys (IF-08 bus names), as the weight file lists them in input_keys.
constexpr const char* kTargetPointsKey = "target_points_mm";

struct ScalarKey {
  const char* name;
  float Observation::*value;
};

constexpr std::array<ScalarKey, 6> kScalarKeys = {{
    {"vx_mm_s", &Observation::vx_mm_s},
    {"vy_mm_s", &Observation::vy_mm_s},
    {"tilt_x_deg", &Observation::tilt_x_deg},
    {"tilt_y_deg", &Observation::tilt_y_deg},
    {"target_tilt_x_deg", &Observation::target_tilt_x_deg},
    {"target_tilt_y_deg", &Observation::target_tilt_y_deg},
}};
constexpr std::size_t kObservationKeyCount = kScalarKeys.size() + 1;  // the scalars and target_points_mm

double finite(double value, const char* name) {
  if (!std::isfinite(value)) {
    throw std::invalid_argument(std::string(name) + " must be a finite number, got " + std::to_string(value));
  }
  return value;
}

// Divided in double and then rounded to float, as Python divides in float64 and then keeps float32.
float scaled(double value, double scale, const char* name) {
  return static_cast<float>(finite(value, name) / scale);
}

// The first kRoutePointCount points; a shorter route repeats its last point (near the exit).
// ASSUMPTION (#64): D.5 says "the next 3 route points" but plan/route sends fewer near the exit. Repeating the
// last point keeps the observation size fixed and shows the model the target it must stop at.
std::array<BoardPoint, kRoutePointCount> padded(const std::vector<BoardPoint>& targets) {
  std::array<BoardPoint, kRoutePointCount> points{};
  for (std::size_t i = 0; i < kRoutePointCount; ++i) {
    points[i] = targets[std::min(i, targets.size() - 1)];
  }
  return points;
}

void append_scalar(const Observation& observation, const std::string& key, std::vector<float>& input) {
  const auto found = std::find_if(kScalarKeys.begin(), kScalarKeys.end(),
                                  [&](const ScalarKey& scalar) { return key == scalar.name; });
  if (found == kScalarKeys.end()) {
    throw std::invalid_argument("unknown observation key " + key);
  }
  input.push_back(observation.*(found->value));
}

void append_points(const Observation& observation, std::vector<float>& input) {
  for (const auto& point : observation.target_points_mm) {
    input.insert(input.end(), point.begin(), point.end());
  }
}

}  // namespace

ObservationBuilder::ObservationBuilder(ObservationScales scales) : scales_(scales) { scales_.validate(); }

const ObservationScales& ObservationBuilder::scales() const { return scales_; }

Observation ObservationBuilder::build(const msg::VisionBall& ball, const msg::PlatformState& tilt,
                                      const TargetTiltDeg& previous_action,
                                      const std::vector<BoardPoint>& targets) const {
  if (targets.empty()) {
    throw std::invalid_argument("the route has no target points");
  }
  Observation observation;
  observation.vx_mm_s = scaled(ball.vx_mm_s, scales_.velocity_mm_s, "vx_mm_s");
  observation.vy_mm_s = scaled(ball.vy_mm_s, scales_.velocity_mm_s, "vy_mm_s");
  observation.tilt_x_deg = scaled(tilt.tilt_x_deg, scales_.tilt_deg, "tilt_x_deg");
  observation.tilt_y_deg = scaled(tilt.tilt_y_deg, scales_.tilt_deg, "tilt_y_deg");
  observation.target_tilt_x_deg = scaled(previous_action.target_tilt_x_deg, scales_.tilt_deg, "target_tilt_x_deg");
  observation.target_tilt_y_deg = scaled(previous_action.target_tilt_y_deg, scales_.tilt_deg, "target_tilt_y_deg");

  const double ball_x_mm = finite(ball.x_mm, "x_mm");
  const double ball_y_mm = finite(ball.y_mm, "y_mm");
  const std::array<BoardPoint, kRoutePointCount> points = padded(targets);
  for (std::size_t i = 0; i < kRoutePointCount; ++i) {
    const double offset_x_mm = finite(points[i].x_mm, kTargetPointsKey) - ball_x_mm;
    const double offset_y_mm = finite(points[i].y_mm, kTargetPointsKey) - ball_y_mm;
    observation.target_points_mm[i] = {static_cast<float>(offset_x_mm / scales_.target_offset_mm),
                                       static_cast<float>(offset_y_mm / scales_.target_offset_mm)};
  }
  return observation;
}

std::vector<float> network_input(const Observation& observation, const std::vector<std::string>& input_keys) {
  const std::set<std::string> distinct_keys(input_keys.begin(), input_keys.end());
  if (input_keys.size() != kObservationKeyCount || distinct_keys.size() != kObservationKeyCount) {
    throw std::invalid_argument("input_keys must name the " + std::to_string(kObservationKeyCount) +
                                " observation keys, each once");
  }
  std::vector<float> input;
  for (const std::string& key : input_keys) {
    if (key == kTargetPointsKey) {
      append_points(observation, input);
    } else {
      append_scalar(observation, key, input);
    }
  }
  return input;
}

}  // namespace ondos::auto_controller
