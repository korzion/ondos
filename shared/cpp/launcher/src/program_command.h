// How the broker and each program of the start order are started (IF-03 "Launcher"), and what each one needs on
// disk before it can start.
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "command.h"
#include "launcher_config.h"
#include "station_paths.h"

namespace ondos::launcher {

// A file a command needs, with what to do when it is missing.
struct RequiredFile {
  std::filesystem::path path;  // empty if the tool was not found at all
  std::string fix;
};

struct ProgramCommand {
  Command command;
  std::vector<RequiredFile> required_files;
};

// The command of a program whose mode is not off.
ProgramCommand program_command(const ProgramSetting& setting, const LauncherConfig& config, const StationPaths& paths);

// The command of a program whose mode is not off, with a given configuration: program_commands() for the station,
// stand-in programs in the tests.
using CommandOf = std::function<Command(const ProgramSetting& setting, const LauncherConfig& config)>;
CommandOf program_commands(const StationPaths& paths);

// Mosquitto with the station broker settings (shared/bus/station.conf), from the repository root, because the
// acl_file path in station.conf is relative to it.
ProgramCommand broker_command(const StationPaths& paths);

// One message per missing file of the broker and of every program that is not off, each one saying what to do.
std::vector<std::string> start_problems(const LauncherConfig& config, const StationPaths& paths);

}  // namespace ondos::launcher
