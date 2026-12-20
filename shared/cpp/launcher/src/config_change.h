// What a configuration saved while the station runs changes (#401, PORTING.md bus fix 6, IF-03 "Launcher").
//
// Only the hardware settings serial_port and camera_index take effect while the station runs: a program whose
// command they change is restarted (the bridge for serial_port, Vision for camera_index; in stub mode neither gets
// them). Every other key takes effect at the next start of the station.
#pragma once

#include <string>
#include <vector>

#include "launcher_config.h"
#include "program_command.h"

namespace ondos::launcher {

struct ConfigChange {
  LauncherConfig config;                // the running configuration with the saved serial_port and camera_index
  std::vector<std::string> restarted;   // the programs whose command changes, in start order
  std::vector<std::string> next_start;  // the keys that differ but take effect at the next start
};

// running: the configuration the station runs with; saved: the file as it was saved.
ConfigChange config_change(const LauncherConfig& running, const LauncherConfig& saved, const CommandOf& command_of);

}  // namespace ondos::launcher
