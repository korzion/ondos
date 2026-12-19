// B-T3 (disconnect, B-R4): offline analysis of capture.log after stopping GameInfo.
//
// Measures the time from `pc gameinfo off` to the glove's "disconnected" pattern (`motor_on,0`),
// checks the quiet window before `gameinfo off`, and checks that GloveData keeps arriving without gaps.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/log_entry.h"

namespace ondos::glove_controller::bt3 {

inline constexpr std::string_view kCommandGameinfoOff = "gameinfo off";
inline constexpr std::string_view kDisconnectedPatternId = "0";
inline constexpr double kDisconnectLimitS = 1.0;        // B-R4 / B.8
inline constexpr double kMeasurementMarginS = 0.02;     // USB/PC read margin
inline constexpr double kMaxGloveDataGapS = 0.3;        // platform GLOVE_DATA_LOSS_MS
inline constexpr double kMinTimeAfterPatternS = 1.0;    // verify GloveData continues after pattern
inline constexpr double kQuietBeforeOffS = 1.5;         // no disconnected pattern while GameInfo flows

struct DisconnectResult {
  bool has_gameinfo_off = false;
  double off_t_s = 0.0;
  std::optional<double> pattern_delay_s;  // from `gameinfo off` to first motor_on,0 after it
  bool is_pattern_played_before_off = false;  // motor_on,0 in [off_t_s - kQuietBeforeOffS, off_t_s)
  bool has_ok_for_off = false;                // receiver confirmed with ok,gameinfo_off at/after off_t_s
  std::optional<double> max_gap_s;            // longest gap between rx lines from off_t_s to capture end
  std::size_t rx_after_pattern_count = 0;
  double time_after_pattern_s = 0.0;  // from disconnected pattern to last entry in capture
  std::vector<std::string> errors;    // "<source>: err,..." lines from glove and receiver
};

DisconnectResult analyse(const std::vector<LogEntry>& entries);

}  // namespace ondos::glove_controller::bt3
