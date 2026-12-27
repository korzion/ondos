#include "run_test/button_table.h"

#include <map>

namespace ondos::control_station::requirement_tests {
namespace {

using msg::State;

constexpr char kEStopButton[] = "e_stop";
constexpr char kResumeButton[] = "resume";

const std::map<std::string, std::set<State>>& allowed_states() {
  static const std::map<std::string, std::set<State>> table{
      {"start", {State::kReady}},
      {"pause", {State::kPlaying}},
      {kResumeButton, {State::kPaused}},
      {"stop", {State::kPlaying, State::kPaused}},
      {"new_game", {State::kFinished}},
      {"set_mode", {State::kSetup, State::kReady}},
      {"clear_e_stop", {State::kEStop}},
      {"read_maze", {State::kSetup, State::kReady, State::kPaused}},
      {"calibrate_camera", {State::kSetup, State::kReady}},
      {"calibrate_glove", {State::kSetup, State::kReady, State::kPaused}},
  };
  return table;
}

}  // namespace

ButtonSet buttons_without_game_manager() { return {kEStopButton}; }

ButtonSet expected_buttons(State state, bool is_route_valid) {
  ButtonSet enabled{kEStopButton};  // IF-07: allowed in any state
  for (const auto& [command, states] : allowed_states()) {
    if (states.count(state) != 0) {
      enabled.insert(command);
    }
  }
  if (!is_route_valid) {
    enabled.erase(kResumeButton);
  }
  return enabled;
}

}  // namespace ondos::control_station::requirement_tests
