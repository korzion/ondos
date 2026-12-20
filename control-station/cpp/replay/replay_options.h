// The command line of the replay program.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "ondos/bus.h"

namespace ondos::control_station {

enum class ReplayMode { kReplay, kFixture, kListen };

struct ReplayOptions {
  ReplayMode mode = ReplayMode::kListen;  // without a mode, as the launcher starts it
  std::filesystem::path file;             // replay and fixture
  double speed = 1.0;                     // replay
  std::filesystem::path recordings = "recordings";  // listen
  BusOptions bus;                         // --host, --port; default: the station broker
};

extern const char* const kReplayUsage;

// arguments: without the program name. Throws std::invalid_argument when they do not fit the usage.
ReplayOptions parse_replay_options(const std::vector<std::string>& arguments);

}  // namespace ondos::control_station
