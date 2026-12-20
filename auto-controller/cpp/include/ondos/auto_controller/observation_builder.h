// ObservationBuilder of D · Auto Controller (design document D.5): the AI's observation, the same one the
// Python ObservationBuilder gives in training (auto-controller/ai/common/observation_builder.py).
//
// The observation has the ball velocity, the measured plate tilt, the previous command and the next route
// points relative to the ball (board frame, D4 units). There is no absolute position, so the same model also
// works on a changed maze. The field names are the bus field names (IF-08).
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <vector>

#include "ondos/auto_controller/observation_scales.h"
#include "ondos/auto_controller/target_tilt.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {

constexpr std::size_t kRoutePointCount = 3;  // the next 3 route points (D.5; plan/route sends up to 3)
constexpr std::size_t kPointDimensions = 2;  // x_mm, y_mm

using RelativePoints = std::array<std::array<float, kPointDimensions>, kRoutePointCount>;

// The scaled observation. float, as the network computes in float32.
struct Observation {
  float vx_mm_s = 0.0F;
  float vy_mm_s = 0.0F;
  float tilt_x_deg = 0.0F;
  float tilt_y_deg = 0.0F;
  float target_tilt_x_deg = 0.0F;  // the previous command
  float target_tilt_y_deg = 0.0F;
  RelativePoints target_points_mm{};  // route points minus the ball position, point by point [x, y]
};

class ObservationBuilder {
 public:
  // Throws std::invalid_argument when a scale is not a finite number > 0.
  explicit ObservationBuilder(ObservationScales scales = {});

  [[nodiscard]] const ObservationScales& scales() const;

  // The scaled observation.
  // ball: vision/ball (x_mm, y_mm, vx_mm_s, vy_mm_s); tilt: platform/state (tilt_x_deg, tilt_y_deg);
  // previous_action: the last published target tilt, (0, 0) after a reset; targets: plan/route
  // target_points_mm (1 to 3 points; more are cut to 3).
  // Throws std::invalid_argument on an empty route or a non-finite value.
  [[nodiscard]] Observation build(const msg::VisionBall& ball, const msg::PlatformState& tilt,
                                  const TargetTiltDeg& previous_action, const std::vector<BoardPoint>& targets) const;

 private:
  ObservationScales scales_;
};

// The network input: the observation values in the order of input_keys (the weight file of
// auto-controller/ai/models/<model_version>.weights.json). target_points_mm gives 6 numbers, point by point:
// x, y, x, y, x, y. Throws std::invalid_argument when input_keys is not the 7 observation keys, each once.
[[nodiscard]] std::vector<float> network_input(const Observation& observation,
                                               const std::vector<std::string>& input_keys);

}  // namespace ondos::auto_controller
