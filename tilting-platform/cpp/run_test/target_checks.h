// The cases of A-T3 and the checks of what the board did with their targets. Plain functions without a bus, so the
// unit tests run them on made-up platform states.
#pragma once

#include <string>
#include <vector>

#include "check_result.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::tilting_platform::requirement_tests {

// One case of cases.json, with the values it takes from "defaults".
struct TargetCase {
  std::string name;
  double target_x_deg = 0.0;
  double target_y_deg = 0.0;
  bool is_applied_expected = false;  // false: the bridge must reject the target
  // The game/state during the case.
  msg::State state = msg::State::kSetup;
  msg::Mode mode = msg::Mode::kGlove;
  std::string maze_id;
  double game_state_age_ms = 0.0;
  // The target message.
  bool is_ai_target = false;  // on ai/target_tilt, otherwise on control/target_tilt
  bool is_replay = false;     // written by the replay tool, otherwise by the Auto Controller
  std::string target_maze_id;
};

// Throws for a missing key or a value the test does not know, so that a typing mistake is not taken for "rejected".
std::vector<TargetCase> target_cases_from(const Json& cases_file);

bool is_level(const msg::PlatformState& state, double tolerance_deg);

// The last state has the target, clamped to max_tilt_deg, from the source of its topic, and no state goes beyond it.
CheckResult check_applied(const TargetCase& target_case, const std::vector<msg::PlatformState>& states,
                          double max_tilt_deg, double tolerance_deg);

// The plate never follows: every state has source none and a level applied tilt.
CheckResult check_rejected(const TargetCase& target_case, const std::vector<msg::PlatformState>& states,
                           double tolerance_deg);

}  // namespace ondos::tilting_platform::requirement_tests
