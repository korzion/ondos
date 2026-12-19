// Whether a bus message came from Replay: its envelope writer is "replay" (IF-03). The panels mark such lines.
#pragma once

#include <string>
#include <string_view>

#include "ondos/json.h"

namespace ondos::control_station {

inline constexpr std::string_view kReplayWriter = "replay";

inline bool is_replayed(const Json& msg) {
  const auto writer = msg.find("writer");
  return writer != msg.end() && writer->is_string() && writer->get<std::string>() == kReplayWriter;
}

}  // namespace ondos::control_station
