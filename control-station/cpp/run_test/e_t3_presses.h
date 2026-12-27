// The presses of E-T3 (fixtures/E-T3/, see its README) and the rules a press must meet. No bus and no window here, so
// the unit tests cover it.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/recording.h"
#include "ondos/test_suite.h"
#include "run_test/command_timing.h"
#include "run_test/ui_log_reader.h"

namespace ondos::control_station::requirement_tests {

struct Press {
  msg::State state = msg::State::kSetup;  // the game state the button is pressed in
  std::string command;                    // the cs/command name of the button
  std::optional<std::string> mode;        // set_mode only: the mode to select first
};

struct PressInputs {
  std::vector<Press> presses;
  std::vector<FixtureLine> maze_lines;  // the maze and a valid route for it, so that Resume can be enabled
  Json game_state;                      // the fields of game/state; its state is replaced before every press
  double rate_hz = 0.0;                 // of game/state
};

// Throws std::exception (what is wrong, for the person who edited the files) if the files cannot be used. The maze_id
// of plan/route and game/state is set to the maze's.
PressInputs load_press_inputs(const TestContext& t);

Json game_state_in(Json game_state, msg::State state);

// The presses whose button the IF-07 table greys out in their state, so that nobody could press them.
std::vector<std::string> presses_not_allowed(const std::vector<Press>& presses);

// "press 1 set_mode in setup", for the PASS/FAIL lines.
std::string press_name(std::size_t number, const Press& press);

// The command that belongs to a click: every click sends one command, so it has the same place among the commands as
// the click has among the clicks. No value if there are fewer commands.
std::optional<ReceivedCommand> command_of_click(const Click& click, const std::vector<Click>& clicks,
                                                const std::vector<ReceivedCommand>& commands);

// What is wrong with the command of a press by IF-07: other fields than the press must send, no request_id, or a
// message that does not match the schema.
std::vector<std::string> command_problems(const Press& press, const Json& message);

}  // namespace ondos::control_station::requirement_tests
