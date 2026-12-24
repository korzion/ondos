// B-T2 (vibration patterns, B-R2): offline analysis of haptic_cases.csv and capture.log.
//
// Measures the glove-clock delay from haptic_rx to motor_on for each case and checks whether the motor
// started when expected (vibration enabled, intensity > 0, and pattern in IF-01 1..4).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/log_entry.h"

namespace ondos::glove_controller::bt2 {

inline constexpr std::uint64_t kClockModuloUs = std::uint64_t{1} << 32;
inline constexpr double kUsPerMs = 1000.0;
// HapticPattern in IF-01: NotMoving (1), AwayFromExit (2), ModeChanged (3), Calibrated (4).
inline constexpr std::array<int, 4> kKnownPatternIds = {1, 2, 3, 4};
inline constexpr std::string_view kCaseMarker = "case";

struct HapticCase {
  int pattern_id = 0;
  int intensity_pct = 0;
  int duration_ms = 0;
  bool is_vibration_enabled = false;

  [[nodiscard]] bool expects_motor() const;

  friend bool operator==(const HapticCase& lhs, const HapticCase& rhs) {
    return lhs.pattern_id == rhs.pattern_id && lhs.intensity_pct == rhs.intensity_pct &&
           lhs.duration_ms == rhs.duration_ms && lhs.is_vibration_enabled == rhs.is_vibration_enabled;
  }

  friend bool operator!=(const HapticCase& lhs, const HapticCase& rhs) { return !(lhs == rhs); }
};

struct CaseResult {
  std::size_t index = 0;
  HapticCase haptic_case;
  std::size_t haptic_rx_count = 0;
  std::size_t motor_on_count = 0;
  std::optional<double> delay_ms;  // first motor_on of this case's pattern after its first haptic_rx
  std::vector<std::string> error_lines;
};

// Parses rows of haptic_cases.csv. Throws std::invalid_argument on missing columns, bad values, or pattern 0.
std::vector<HapticCase> parse_cases(std::string_view text);

// Returns one CaseResult per input case; a case with no marker in `entries` has counts of 0.
std::vector<CaseResult> analyse(const std::vector<HapticCase>& cases, const std::vector<LogEntry>& entries);

}  // namespace ondos::glove_controller::bt2
