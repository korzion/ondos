#include "run_test/e_t3_presses.h"

#include <map>
#include <stdexcept>

#include "fixtures/timer_period.h"
#include "ondos/generated/topics.h"
#include "run_test/button_table.h"
#include "run_test/fixture_lines.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr char kPressesFile[] = "presses.json";
constexpr char kGameStateFile[] = "game_state.json";
constexpr char kMazeFile[] = "maze.jsonl";
constexpr char kSetModeCommand[] = "set_mode";
constexpr char kCommandWriter[] = "cs_app";

Press read_press(const Json& entry) {
  Press press;
  const auto state = entry.at("state").get<std::string>();
  if (!msg::from_string(state, press.state)) {
    throw std::runtime_error(std::string(kPressesFile) + ": " + entry.dump() + " has an unknown state");
  }
  press.command = entry.at("press").get<std::string>();
  if (entry.contains("mode")) {
    press.mode = entry.at("mode").get<std::string>();
  }
  msg::Mode mode{};
  const bool is_mode_right =
      press.command == kSetModeCommand ? press.mode && msg::from_string(*press.mode, mode) : !press.mode;
  if (!is_mode_right) {
    throw std::runtime_error(std::string(kPressesFile) + ": " + entry.dump() +
                             ": set_mode needs a mode of IF-07, the other buttons have none");
  }
  return press;
}

// The fields besides the envelope and request_id. mode is set for set_mode only; no button of E-T3 sends the others.
std::map<std::string, Json> expected_fields(const Press& press) {
  return {{"cmd", press.command},
          {"mode", press.mode ? Json(*press.mode) : Json(nullptr)},
          {"file", nullptr},
          {"speed", nullptr},
          {"target_cell", nullptr},
          {"writer", kCommandWriter}};
}

}  // namespace

PressInputs load_press_inputs(const TestContext& t) {
  PressInputs inputs;
  const Json presses = t.load_json(kPressesFile);
  for (const Json& entry : presses.at("presses")) {
    inputs.presses.push_back(read_press(entry));
  }
  if (inputs.presses.empty()) {
    throw std::runtime_error(std::string(kPressesFile) + ": no presses");
  }
  inputs.maze_lines = read_fixture_lines(t, kMazeFile);
  const Json maze_id = message_on(inputs.maze_lines, topics::kVisionMaze, kMazeFile).at("maze_id");
  for (FixtureLine& line : inputs.maze_lines) {
    line.message["maze_id"] = maze_id;
  }
  const Json game_state = t.load_json(kGameStateFile);
  inputs.game_state = game_state.at("msg");
  inputs.game_state["maze_id"] = maze_id;
  inputs.rate_hz = game_state.at("rate_hz").get<double>();
  period_from_rate(inputs.rate_hz, kGameStateFile);  // throws if the rate cannot be used
  return inputs;
}

Json game_state_in(Json game_state, msg::State state) {
  game_state["state"] = msg::to_string(state);
  return game_state;
}

// ASSUMPTION: the replay buttons are not part of E-T3 (rule 9, recorded in #90): they need the replay tool and a
// recording. They are not in the button table, so a press of one is refused here.
std::vector<std::string> presses_not_allowed(const std::vector<Press>& presses) {
  std::vector<std::string> names;
  for (std::size_t i = 0; i < presses.size(); ++i) {
    if (expected_buttons(presses[i].state, true).count(presses[i].command) == 0) {
      names.push_back(press_name(i + 1, presses[i]));
    }
  }
  return names;
}

std::string press_name(std::size_t number, const Press& press) {
  return "press " + std::to_string(number) + " " + press.command + " in " + std::string(msg::to_string(press.state));
}

std::optional<ReceivedCommand> command_of_click(const Click& click, const std::vector<Click>& clicks,
                                                const std::vector<ReceivedCommand>& commands) {
  std::size_t clicks_before = 0;
  while (clicks_before < clicks.size() && clicks[clicks_before].t_s < click.t_s) {
    ++clicks_before;
  }
  if (clicks_before >= commands.size()) {
    return std::nullopt;
  }
  return commands[clicks_before];
}

std::vector<std::string> command_problems(const Press& press, const Json& message) {
  std::vector<std::string> problems;
  for (const auto& [field, expected] : expected_fields(press)) {
    const Json got = message.value(field, Json(nullptr));
    if (got != expected) {
      problems.push_back(field + " is " + got.dump() + ", expected " + expected.dump());
    }
  }
  if (!message.value("request_id", Json(nullptr)).is_string()) {
    problems.emplace_back("no request_id");
  }
  for (const std::string& problem : message_problems({{0.0, std::string(topics::kCsCommand), message}})) {
    problems.push_back(problem);
  }
  return problems;
}

}  // namespace ondos::control_station::requirement_tests
