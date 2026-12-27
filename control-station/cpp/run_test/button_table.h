// The buttons that must be enabled in each game state (E-T2). Typed in from the design document, not taken from the
// app or from is_command_allowed, so the app is not checked against itself.
#pragma once

#include <set>
#include <string>

#include "ondos/generated/messages.h"

namespace ondos::control_station::requirement_tests {

using ButtonSet = std::set<std::string>;  // cs/command names, as in the UI log

// E.8 "GameManager stops": the game buttons are disabled, E-stop stays enabled.
ButtonSet buttons_without_game_manager();

// The "Allowed in" column of the IF-07 cs/command table, for every command with a button. The replay commands have
// their own controls and are not part of E-T2. Resume also needs a valid route (section 5.3).
ButtonSet expected_buttons(msg::State state, bool is_route_valid);

}  // namespace ondos::control_station::requirement_tests
