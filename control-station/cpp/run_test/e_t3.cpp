// E-T3 Commands (E-R2). Inputs and checks: control-station/fixtures/E-T3/README.md.
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "fixtures/pretend_game_manager.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fixture_player.h"
#include "ondos/generated/topics.h"
#include "run_test/app_session.h"
#include "run_test/e_t3_presses.h"
#include "run_test/e_tests.h"
#include "run_test/fixture_lines.h"
#include "run_test/joined.h"
#include "run_test/press_prompt.h"
#include "run_test/request_ids.h"
#include "run_test/stand_in_loop.h"
#include "run_test/test_inputs.h"
#include "run_test/ui_log_reader.h"

namespace ondos::control_station::requirement_tests {
namespace {

namespace fs = std::filesystem;

// After a click, commands are collected this long, so a late one is reported with its delay.
constexpr double kCommandWaitS = 1.0;

// params.json; the README says what each value means.
struct Params {
  fs::path ui_log;
  double max_delay_ms = 0.0;
  double press_timeout_s = 0.0;
  double state_settle_s = 0.0;
};

Params read_params(const TestContext& t) {
  const Json json = t.load_json("params.json");
  Params params;
  params.ui_log = module_path(json.at("ui_log_path").get<std::string>());
  params.max_delay_ms = json.at("max_delay_ms").get<double>();
  params.press_timeout_s = json.at("press_timeout_s").get<double>();
  params.state_settle_s = json.at("state_settle_ms").get<double>() / kMsPerS;
  return params;
}

// Everything the test sends must match its schema: the maze, and game/state in the state of every press.
std::vector<FixtureLine> sent_messages(const PressInputs& inputs) {
  std::vector<FixtureLine> lines = inputs.maze_lines;
  for (const Press& press : inputs.presses) {
    lines.push_back({0.0, std::string(topics::kGameState), game_state_in(inputs.game_state, press.state)});
  }
  return lines;
}

void play_maze(const fs::path& file, const std::vector<FixtureLine>& lines, const BusOptions& broker) {
  write_fixture_lines(file, lines);
  EventLoop loop;
  FixturePlayer(loop, file, broker).play();
}

// One run of the test, while the app and the pretend GameManager run.
class PressRun {
 public:
  PressRun(TestContext& t, const Params& params, AppSession& session, StandInLoop& stand_ins,
           PretendGameManager& game_manager)
      : t_(t),
        params_(params),
        prompt_(session, params.ui_log, params.press_timeout_s),
        stand_ins_(stand_ins),
        game_manager_(game_manager) {}

  // Asks for one press and checks what the app sends for it.
  void check_press(std::size_t number, std::size_t count, const Press& press) {
    const std::string name = press_name(number, press);
    stand_ins_.post([this, state = press.state] { game_manager_.set_state(state); });
    std::this_thread::sleep_for(to_ms(params_.state_settle_s));
    if (!is_enabled(press.command)) {
      t_.check(name + ": button pressed", false, "the app shows it disabled, so nobody can press it");
      return;
    }
    const double asked_s = now_s();
    prompt_.ask(number, count, press.mode ? "select \"" + *press.mode + "\" in the mode list, then " : "",
                press.command);
    const std::optional<Click> click = prompt_.wait_for_press(asked_s, press.command);
    if (!t_.check(name + ": button pressed", click.has_value(), click ? "" : prompt_.missing_press_detail())) {
      return;
    }
    std::this_thread::sleep_for(to_ms(kCommandWaitS));
    check_command(name, press, *click, asked_s);
  }

 private:
  [[nodiscard]] bool is_enabled(const std::string& command) const {
    const auto enabled = enabled_buttons_at(read_ui_log(params_.ui_log), now_s());
    return enabled && enabled->count(command) != 0;
  }

  // E-R2 for one press: one correct command for every click, on the bus in time. Clicks and commands are collected
  // from the prompt, not from the click, because the clocks of the app and the test can differ by a few ms; so clicks
  // on other buttons before the named one count too, and their commands come first.
  // ASSUMPTION: not in the design document (rule 9, recorded in #90).
  void check_command(const std::string& name, const Press& press, const Click& click, double asked_s) {
    const double end_s = click.t_s + kCommandWaitS;
    const std::vector<Click> clicks = clicks_between(read_ui_log(params_.ui_log), asked_s, end_s);
    const std::vector<ReceivedCommand> commands = stand_ins_.commands_between(asked_s, end_s);
    std::vector<std::string> sent;
    for (const ReceivedCommand& command : commands) {
      sent.push_back(command.message.value("cmd", Json(nullptr)).dump());
    }
    t_.check(name + ": one command per click", commands.size() == clicks.size(),
             std::to_string(clicks.size()) + " click(s), " + std::to_string(commands.size()) +
                 " command(s): " + joined(sent));
    const std::optional<ReceivedCommand> command = command_of_click(click, clicks, commands);
    if (!command) {
      return;
    }
    const std::vector<std::string> problems = command_problems(press, command->message);
    t_.check(name + ": correct command", problems.empty(), problems.empty() ? press.command : joined(problems, "; "));
    const DelayResult delay = check_delay(click.t_s, command->t_recv_s, params_.max_delay_ms);
    t_.check(name + ": on the bus within " + short_text(params_.max_delay_ms) + " ms", delay.is_ok, delay.detail);
  }

  TestContext& t_;
  const Params& params_;
  PressPrompt prompt_;
  StandInLoop& stand_ins_;
  PretendGameManager& game_manager_;
};

void check_presses(TestContext& t, const Params& params, const PressInputs& inputs, AppSession& session,
                   StandInLoop& stand_ins, PretendGameManager& game_manager) {
  if (!check_app_sees_game_manager(t, params.ui_log)) {
    return;
  }
  PressRun run(t, params, session, stand_ins, game_manager);
  for (std::size_t i = 0; i < inputs.presses.size() && session.is_app_running(); ++i) {
    run.check_press(i + 1, inputs.presses.size(), inputs.presses[i]);
  }
  std::vector<Json> messages;
  for (const ReceivedCommand& command : stand_ins.commands()) {
    messages.push_back(command.message);
  }
  const std::vector<std::string> repeated = repeated_request_ids(messages);
  t.check("every command has its own request_id", repeated.empty(), joined(repeated));
  check_ran_to_the_end(t, session, stand_ins);
}

}  // namespace

void e_t3(TestContext& t, const BusOptions& broker) {
  const auto params = load_or_fail(t, "params.json can be used", [&t] { return read_params(t); });
  if (!params) {
    return;
  }
  const auto inputs = load_or_fail(t, "the fixture files can be used", [&t] { return load_press_inputs(t); });
  if (!inputs) {
    return;
  }
  const std::vector<std::string> not_allowed = presses_not_allowed(inputs->presses);
  if (!t.check("every press is allowed in its state by IF-07", not_allowed.empty(), joined(not_allowed, "; ")) ||
      !check_messages(t, sent_messages(*inputs))) {
    return;
  }
  AppSession session(t, broker, params->ui_log, retained_game_topics());
  if (!session.start()) {
    return;
  }
  play_maze(params->ui_log.parent_path() / "e-t3-input.jsonl", inputs->maze_lines, broker);
  StandInLoop stand_ins(broker);
  PretendGameManager game_manager(stand_ins.loop(), broker,
                                  game_state_in(inputs->game_state, inputs->presses.front().state), inputs->rate_hz);
  game_manager.start();
  stand_ins.run_while([&] { check_presses(t, *params, *inputs, session, stand_ins, game_manager); });
}

}  // namespace ondos::control_station::requirement_tests
