#include "game_manager/game_variables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

#include "ondos/variable_rules.h"

namespace ondos::control_station {
namespace {

constexpr std::string_view kGameKey = "game";

struct VariableField {
  std::string_view name;
  double GameVariables::*field;
};

constexpr std::array<VariableField, 8> kVariableFields = {{
    {"not_moving_time_s", &GameVariables::not_moving_time_s},
    {"not_moving_radius_mm", &GameVariables::not_moving_radius_mm},
    {"away_hold_time_s", &GameVariables::away_hold_time_s},
    {"warning_cooldown_s", &GameVariables::warning_cooldown_s},
    {"ball_lost_pause_s", &GameVariables::ball_lost_pause_s},
    {"glove_lost_pause_s", &GameVariables::glove_lost_pause_s},
    {"exit_hold_frames", &GameVariables::exit_hold_frames},
    {"time_limit_s", &GameVariables::time_limit_s},
}};

double GameVariables::*field_of(std::string_view name) {
  const auto found = std::find_if(kVariableFields.begin(), kVariableFields.end(),
                                  [name](const VariableField& variable) { return variable.name == name; });
  if (found == kVariableFields.end()) {
    throw std::logic_error("no GameVariables field for the game variable " + std::string(name));
  }
  return found->field;
}

// {name: value}. A whole-number variable is written as an integer, as the TypeScript version wrote it.
Json values_as_json(const GameVariables& values) {
  Json json = Json::object();
  for (const VariableRule& rule : variable_rules(kGameKey)) {
    const double value = values.*field_of(rule.name);
    if (rule.type == VariableType::kInt) {
      json[std::string(rule.name)] = static_cast<std::int64_t>(std::llround(value));
    } else {
      json[std::string(rule.name)] = value;
    }
  }
  return json;
}

}  // namespace

GameVariables default_game_variables() { return apply_variable_changes(GameVariables{}, default_variables(kGameKey)); }

GameVariables apply_variable_changes(const GameVariables& current, const Json& checked_values) {
  GameVariables next = current;
  for (const VariableField& variable : kVariableFields) {
    const auto value = checked_values.find(variable.name);
    if (value != checked_values.end()) {
      next.*variable.field = value->get<double>();
    }
  }
  return next;
}

msg::VariablesSpec build_variables_spec(const GameVariables& values) {
  return ondos::build_variables_spec(kGameKey, values_as_json(values));
}

}  // namespace ondos::control_station
