// Control variables of the game key (E.7, IF-07): start values, limits, clamping and game/variables_spec.
// Names come from shared/interfaces/variables.json (key "game"); the Bus rejects any other name.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// Start values from E.7.
struct GameVariables {
  double not_moving_time_s = 3.0;
  double not_moving_radius_mm = 5.0;
  double away_hold_time_s = 1.5;
  double warning_cooldown_s = 3.0;
  double ball_lost_pause_s = 2.0;
  double glove_lost_pause_s = 1.0;
  double exit_hold_frames = 15.0;  // a whole number; kept as double so every variable shares one table
  double time_limit_s = 0.0;       // 0 = no time limit: a spec value cannot be null, so "off" is 0
};

// IF-07: checks and clamps every received value. changes is a cs/variables/game message; names that are not game
// variables (the envelope) and values that are not numbers are skipped.
GameVariables apply_variable_changes(const GameVariables& current, const Json& changes);

// IF-07 checks: the reason a cs/variables/game message is rejected (a game variable whose value is not a number), or
// empty when every game variable in it is a number.
std::optional<std::string> find_invalid_variable(const Json& changes);

// One text per value outside its limits, e.g. "exit_hold_frames limited to 120", for the reason of the done reply.
std::vector<std::string> describe_limited_values(const Json& changes);

// The fields of game/variables_spec (IF-07).
msg::VariablesSpec build_variables_spec(const GameVariables& values);

}  // namespace ondos::control_station
