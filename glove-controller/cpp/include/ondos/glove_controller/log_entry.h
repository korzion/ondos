// One timestamped line of a bench session capture.log (B-T2, B-T3, B-T4).
// Shared by the offline analyses (#294) and the session_log parser (#295).
#pragma once

#include <string>
#include <string_view>

namespace ondos::glove_controller {

inline constexpr std::string_view kSourceGlove = "glove";
inline constexpr std::string_view kSourceReceiver = "receiver";
inline constexpr std::string_view kSourcePc = "pc";

struct LogEntry {
  double t_s = 0.0;
  std::string source;
  std::string text;

  friend bool operator==(const LogEntry& lhs, const LogEntry& rhs) {
    return lhs.t_s == rhs.t_s && lhs.source == rhs.source && lhs.text == rhs.text;
  }

  friend bool operator!=(const LogEntry& lhs, const LogEntry& rhs) { return !(lhs == rhs); }
};

}  // namespace ondos::glove_controller
