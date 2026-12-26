// GameManager's own file of variable values (IF-07, C++ versions): cs/variables/game is not retained, so GameManager
// keeps its values in this file and loads them at start. The format is the bridge's (#323 review):
// {"game": {name: value}}.
#pragma once

#include <filesystem>

#include "game_manager/game_variables.h"

namespace ondos::control_station {

// The saved values on top of the defaults. A missing file is no problem (the defaults, no warning); a file that cannot
// be read, is not JSON or has the wrong shape is logged and the defaults stay. Each value passes the checks of
// cs/variables/game on its own, as in the bridge: one of the wrong type is logged and only its default stays, one
// outside its limits is limited and logged.
GameVariables load_game_variables_file(const std::filesystem::path& file);

// Writes the values to a temporary file next to the file and renames it over the old one, so a crash never leaves half
// a file. A failure is logged and does not throw: GameManager goes on with the values it has.
void save_game_variables_file(const std::filesystem::path& file, const GameVariables& values);

}  // namespace ondos::control_station
