// B-T4 (calibration and signs, B-R3): offline analysis of capture.log across held and tilted phases.
#pragma once

#include <array>
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/log_entry.h"

namespace ondos::glove_controller::bt4 {

inline constexpr std::string_view kCalibrateMarker = "calibrate";
inline constexpr std::string_view kMotorOnLine = "motor_on";
inline constexpr int kCalibratedPatternId = 4;  // HapticPattern::Calibrated (IF-01)
inline constexpr std::string_view kPhaseMarker = "phase";
inline constexpr std::string_view kPhaseEndMarker = "phase_end";

inline constexpr std::string_view kPhaseHoldA = "hold_a";
inline constexpr std::string_view kPhaseRight = "right";
inline constexpr std::string_view kPhaseLeft = "left";
inline constexpr std::string_view kPhaseForward = "forward";
inline constexpr std::string_view kPhaseBack = "back";
inline constexpr std::string_view kPhasePositionB = "position_b";
inline constexpr std::string_view kPhaseHoldB = "hold_b";

inline constexpr std::array<std::string_view, 7> kPhases = {
    kPhaseHoldA, kPhaseRight, kPhaseLeft, kPhaseForward, kPhaseBack, kPhasePositionB, kPhaseHoldB,
};

enum class Axis { kX, kY };

struct TiltPhaseSpec {
  std::string_view phase;
  Axis axis;
  int sign;  // +1 or -1
};

inline constexpr std::array<TiltPhaseSpec, 4> kTiltPhases = {{
    {kPhaseRight, Axis::kX, +1},
    {kPhaseLeft, Axis::kX, -1},
    {kPhaseForward, Axis::kY, +1},
    {kPhaseBack, Axis::kY, -1},
}};

inline constexpr double kHeldLimitDeg = 1.0;               // B-R3: held position reads 0 +/- 1 deg
inline constexpr double kMinTiltDeg = 10.0;                // minimum expected tilt on active axis
inline constexpr double kMinPositionBDifferenceDeg = 5.0;  // minimum distance of position B from A
inline constexpr std::size_t kMinSamples = 20;             // >= 0.4 s at 50 Hz

struct PhaseReading {
  std::size_t sample_count = 0;
  double mean_x_deg = 0.0;
  double mean_y_deg = 0.0;
  double max_abs_x_deg = 0.0;
  double max_abs_y_deg = 0.0;
  bool is_calibrated_always = false;  // every rx line in the phase had is_calibrated != 0
};

struct Bt4Result {
  std::map<std::string, PhaseReading> readings;  // only phases present in the capture
  std::size_t calibrate_ack_count = 0;           // receiver ok,calibrate lines
  std::vector<bool> calibrate_motor_on;          // per calibrate command: glove motor_on,4 before next phase?
  std::vector<std::string> errors;               // "<source>: err,..." lines from glove and receiver
};

Bt4Result analyse(const std::vector<LogEntry>& entries);

[[nodiscard]] double tilt_change_deg(const PhaseReading& reading, Axis axis);

// How far position B reads from the zero of the first calibration (the larger of the two axes).
[[nodiscard]] double position_b_difference_deg(const PhaseReading& reading);

}  // namespace ondos::glove_controller::bt4
