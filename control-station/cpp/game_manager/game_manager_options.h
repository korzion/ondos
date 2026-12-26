// The command line of the game_manager program:
//
//   game_manager [mqtt://host:port] [--config FILE]
//
// The broker address keeps the form of the TypeScript version, so the E test runner can start either one. --config
// names the file of the variable values (variables_file.h), as the bridge's --config does; a test passes its own file
// so that its changes do not stay for the next run.
#pragma once

#include <filesystem>

#include "ondos/bus.h"

namespace ondos::control_station {

struct GameManagerOptions {
  BusOptions broker;                    // empty: the station broker of shared/interfaces/constants.json
  std::filesystem::path variables_file;  // default: control-station/cpp/config/game_manager_config.json
};

// Throws std::invalid_argument for --config without a file, more than one broker address or a bad port.
GameManagerOptions parse_game_manager_options(int argc, char** argv);

}  // namespace ondos::control_station
