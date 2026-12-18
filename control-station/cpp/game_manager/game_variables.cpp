#include "game_manager/game_variables.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace ondos::control_station {
namespace {

struct NumberVariableSpec {
  std::string_view name;
  double GameVariables::*field;
  double min;
  double max;
  double step;
  bool is_live;
  bool is_integer;
  std::string_view description;
};

// E.7 gives no limits or steps; the min / max / step below are ours (as in game_variables.ts).
// The start values are the defaults of GameVariables.
constexpr std::array<NumberVariableSpec, 8> kGameVariableSpecs = {{
    {"not_moving_time_s", &GameVariables::not_moving_time_s, 0.5, 30, 0.5, true, false,
     "Time the ball must stay still before the not_moving warning"},
    {"not_moving_radius_mm", &GameVariables::not_moving_radius_mm, 1, 50, 1, true, false,
     "Movement inside this radius counts as still"},
    {"away_hold_time_s", &GameVariables::away_hold_time_s, 0.5, 30, 0.5, true, false,
     "Time the distance must stay larger before away_from_exit"},
    {"warning_cooldown_s", &GameVariables::warning_cooldown_s, 0.5, 60, 0.5, true, false,
     "Minimum time between repeated warnings of one kind"},
    {"ball_lost_pause_s", &GameVariables::ball_lost_pause_s, 0.5, 10, 0.5, true, false,
     "Time without the ball before paused"},
    {"glove_lost_pause_s", &GameVariables::glove_lost_pause_s, 0.2, 10, 0.1, true, false,
     "Time without the glove before paused (glove mode)"},
    {"exit_hold_frames", &GameVariables::exit_hold_frames, 1, 120, 1, false, true,
     "Consecutive is_on_exit frames that finish the game"},
    {"time_limit_s", &GameVariables::time_limit_s, 0, 600, 10, false, false, "Optional game time limit; 0 = off"},
}};

double clamp_value(const NumberVariableSpec& spec, double value) {
  const double clamped = std::clamp(value, spec.min, spec.max);
  return spec.is_integer ? std::round(clamped) : clamped;
}

// A whole-number variable is written as an integer, as the TypeScript version wrote it.
Json spec_number(const NumberVariableSpec& spec, double value) {
  if (spec.is_integer) {
    return static_cast<long long>(value);
  }
  return value;
}

}  // namespace

GameVariables apply_variable_changes(const GameVariables& current, const Json& changes) {
  GameVariables next = current;
  for (const NumberVariableSpec& spec : kGameVariableSpecs) {
    const auto value = changes.find(spec.name);
    if (value == changes.end() || !value->is_number()) {
      continue;
    }
    const double number = value->get<double>();
    if (std::isfinite(number)) {
      next.*spec.field = clamp_value(spec, number);
    }
  }
  return next;
}

std::optional<std::string> find_invalid_variable(const Json& changes) {
  for (const NumberVariableSpec& spec : kGameVariableSpecs) {
    const auto value = changes.find(spec.name);
    if (value != changes.end() && !value->is_number()) {
      return std::string(spec.name) + " must be a number";
    }
  }
  return std::nullopt;
}

std::vector<std::string> describe_limited_values(const Json& changes) {
  std::vector<std::string> limited;
  for (const NumberVariableSpec& spec : kGameVariableSpecs) {
    const auto value = changes.find(spec.name);
    if (value == changes.end() || !value->is_number()) {
      continue;
    }
    const double number = value->get<double>();
    if (number < spec.min || number > spec.max) {
      limited.push_back(std::string(spec.name) + " limited to " + spec_number(spec, clamp_value(spec, number)).dump());
    }
  }
  return limited;
}

msg::VariablesSpec build_variables_spec(const GameVariables& values) {
  const GameVariables defaults;
  msg::VariablesSpec spec;
  for (const NumberVariableSpec& variable : kGameVariableSpecs) {
    msg::VariableSpecEntry entry;
    entry.name = std::string(variable.name);
    entry.value = spec_number(variable, values.*variable.field);
    entry.default_value = spec_number(variable, defaults.*variable.field);
    entry.min = variable.min;
    entry.max = variable.max;
    entry.step = variable.step;
    entry.is_live = variable.is_live;
    entry.description = std::string(variable.description);
    spec.variables.push_back(std::move(entry));
  }
  return spec;
}

}  // namespace ondos::control_station
