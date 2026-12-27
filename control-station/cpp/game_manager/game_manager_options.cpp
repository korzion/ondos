#include "game_manager/game_manager_options.h"

#include <stdexcept>
#include <string_view>
#include <vector>

#include "program_support/program_support.h"

#ifndef ONDOS_GAME_MANAGER_DEFAULT_CONFIG
#error "ONDOS_GAME_MANAGER_DEFAULT_CONFIG is set by CMake: <source>/control-station/cpp/config/game_manager_config.json"
#endif

namespace ondos::control_station {
namespace {

constexpr std::string_view kConfigOption = "--config";

}  // namespace

// --config is taken out here; what is left is the broker address, read by the parser the other E programs use.
GameManagerOptions parse_game_manager_options(int argc, char** argv) {
  GameManagerOptions options;
  options.variables_file = std::filesystem::u8path(ONDOS_GAME_MANAGER_DEFAULT_CONFIG);
  std::vector<char*> broker_args = {argv[0]};
  for (int i = 1; i < argc; ++i) {
    if (std::string_view(argv[i]) != kConfigOption) {
      broker_args.push_back(argv[i]);
      continue;
    }
    if (i + 1 >= argc) {
      throw std::invalid_argument("--config needs a file");
    }
    options.variables_file = std::filesystem::path(argv[++i]);  // argv is in the ANSI code page
  }
  options.broker = parse_broker_options(static_cast<int>(broker_args.size()), broker_args.data());
  return options;
}

}  // namespace ondos::control_station
