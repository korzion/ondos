// Control variables of the game key (E.7, IF-07). Their defaults, limits and checks are the shared rules of
// shared/interfaces/variables.json (ondos/variable_rules.h, #266); this file only keeps the values in fields.
#pragma once

#include <string_view>

#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// The key of GameManager's variables: cs/variables/game, game/variables_spec and the game rules of variables.json.
inline constexpr std::string_view kGameKey = "game";

// The values in use. Only default_game_variables() makes a new one, so no code can start from zeros, with which a
// game would finish or pause at once (#398 review); change it with apply_variable_changes().
struct GameVariables {
  double not_moving_time_s = 0.0;
  double not_moving_radius_mm = 0.0;
  double away_hold_time_s = 0.0;
  double warning_cooldown_s = 0.0;
  double ball_lost_pause_s = 0.0;
  double glove_lost_pause_s = 0.0;
  double exit_hold_frames = 0.0;  // a whole number; kept as double like the other fields
  double time_limit_s = 0.0;      // 0 = no time limit: a spec value cannot be null, so "off" is 0

 private:
  GameVariables() = default;
  friend GameVariables default_game_variables();
};

// The defaults of the game key in shared/interfaces/variables.json. Throws std::logic_error when a field above has no
// rule there or a rule has no field: variables.json and this file are out of step.
GameVariables default_game_variables();

// checked_values is VariableChanges::values of check_variable_changes: every value is already of the right type and
// limited. A variable that is not in it keeps its current value.
GameVariables apply_variable_changes(const GameVariables& current, const Json& checked_values);

// {name: value} of every game variable, as the spec and the variables file write them.
Json game_variables_json(const GameVariables& values);

// The fields of game/variables_spec (IF-07).
msg::VariablesSpec build_variables_spec(const GameVariables& values);

}  // namespace ondos::control_station
