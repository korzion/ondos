// E-T2 Button states (E-R2). Inputs and checks: control-station/fixtures/E-T2/README.md.
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iterator>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fixture_player.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "run_test/app_session.h"
#include "run_test/button_table.h"
#include "run_test/e_t2_timeline.h"
#include "run_test/e_tests.h"
#include "run_test/fixture_lines.h"
#include "run_test/joined.h"
#include "run_test/test_inputs.h"
#include "run_test/ui_log_reader.h"
#include "run_test/wait_until.h"

namespace ondos::control_station::requirement_tests {
namespace {

namespace fs = std::filesystem;
using std::chrono::milliseconds;

constexpr double kStepCheckMarginS = 0.1;  // the buttons of a step are read this long before the next step starts
constexpr msg::State kAllStates[] = {msg::State::kSetup,  msg::State::kReady,    msg::State::kPlaying,
                                     msg::State::kPaused, msg::State::kFinished, msg::State::kEStop};

// params.json; the README says what each value means.
struct Params {
  fs::path ui_log;
  double step_s = 0.0;
  double ui_settle_s = 0.0;
  milliseconds no_game_manager_wait{0};
};

struct ReceivedState {
  msg::State state = msg::State::kSetup;
  double since_s = 0.0;  // when the first game/state with this state arrived
};

// What one run gave: the changes of game/state and the app's UI log.
struct RunResult {
  double start_s = 0.0;  // the wall-clock time of fixture time 0
  std::vector<ReceivedState> states;
  std::vector<Json> ui_log;
};

Params read_params(const TestContext& t) {
  const Json json = t.load_json("params.json");
  Params params;
  params.ui_log = module_path(json.at("ui_log_path").get<std::string>());
  params.step_s = json.at("step_s").get<double>();
  params.ui_settle_s = json.at("ui_settle_ms").get<double>() / kMsPerS;
  params.no_game_manager_wait = to_ms(json.at("no_game_manager_wait_s").get<double>());
  return params;
}

std::vector<ReceivedState> state_changes(const std::vector<ObservedMessage>& messages) {
  std::vector<ReceivedState> changes;
  for (const ObservedMessage& received : messages) {
    msg::State state{};
    if (!received.message.is_object() || !msg::from_string(received.message.at("state").get<std::string>(), state)) {
      continue;  // an empty message clears the topic
    }
    if (changes.empty() || changes.back().state != state) {
      changes.push_back({state, received.t_recv_s});
    }
  }
  return changes;
}

RunResult play_and_watch(TestContext& t, const BusOptions& broker, const Params& params, const Timeline& timeline) {
  const fs::path fixture = params.ui_log.parent_path() / "e-t2-input.jsonl";
  write_fixture_lines(fixture, timeline.lines);
  EventLoop loop;
  FixturePlayer player(loop, fixture, broker);
  RunResult run;
  const auto received = t.observe({std::string(topics::kGameState)}, to_ms(timeline.intervals.back().end_s), [&] {
    run.start_s = now_s();
    player.play();
  });
  run.states = state_changes(received);
  run.ui_log = read_ui_log(params.ui_log);
  return run;
}

std::optional<ReceivedState> state_at(const std::vector<ReceivedState>& states, double moment_s) {
  std::optional<ReceivedState> current;
  for (const ReceivedState& state : states) {
    if (state.since_s <= moment_s) {
      current = state;
    }
  }
  return current;
}

std::vector<std::string> only_in(const ButtonSet& first, const ButtonSet& second) {
  std::vector<std::string> names;
  std::set_difference(first.begin(), first.end(), second.begin(), second.end(), std::back_inserter(names));
  return names;
}

void check_buttons(TestContext& t, const std::string& name, const ButtonSet& expected,
                   const std::optional<ButtonSet>& shown) {
  if (!shown) {
    t.check(name, false, "the UI log has no line yet from the game panel and the top bar");
    return;
  }
  const std::vector<std::string> missing = only_in(expected, *shown);
  const std::vector<std::string> extra = only_in(*shown, expected);
  std::vector<std::string> problems;
  if (!missing.empty()) {
    problems.push_back("should be enabled: " + joined(missing));
  }
  if (!extra.empty()) {
    problems.push_back("should be disabled: " + joined(extra));
  }
  t.check(name, problems.empty(), problems.empty() ? joined(*shown) : joined(problems, "; "));
}

// The buttons at the end of a step against the table, for the state GameManager is really in. Returns that state.
std::optional<msg::State> check_step(TestContext& t, const StepInterval& step, const RunResult& run,
                                     double ui_settle_s) {
  const double moment_s = run.start_s + step.end_s - kStepCheckMarginS;
  const std::optional<ReceivedState> current = state_at(run.states, moment_s);
  if (!current) {
    t.check(step.label + ": game/state received", false);
    return std::nullopt;
  }
  const std::string name = step.label + ": buttons in " + std::string(msg::to_string(current->state));
  const double age_s = moment_s - current->since_s;
  if (age_s < ui_settle_s) {
    t.check(name, false, "the state began " + std::to_string(to_ms(age_s).count()) +
                             " ms before the check, less than ui_settle_ms; make step_s longer");
  } else {
    check_buttons(t, name, expected_buttons(current->state, step.is_route_valid),
                  enabled_buttons_at(run.ui_log, moment_s));
  }
  return current->state;
}

void check_steps(TestContext& t, const Timeline& timeline, const RunResult& run, double ui_settle_s) {
  std::set<msg::State> reached;
  std::vector<std::string> without_e_stop;
  for (const StepInterval& step : timeline.intervals) {
    if (const auto state = check_step(t, step, run, ui_settle_s)) {
      reached.insert(*state);
    }
    const auto shown = enabled_buttons_at(run.ui_log, run.start_s + step.end_s - kStepCheckMarginS);
    if (!shown || shown->count("e_stop") == 0) {
      without_e_stop.push_back(step.label);
    }
  }
  std::vector<std::string_view> not_reached;
  for (const msg::State state : kAllStates) {
    if (reached.count(state) == 0) {
      not_reached.push_back(msg::to_string(state));
    }
  }
  t.check("every game state was reached", not_reached.empty(),
          not_reached.empty() ? "" : "not reached: " + joined(not_reached));
  t.check("E-stop enabled at every step", without_e_stop.empty(),
          without_e_stop.empty() ? "" : "disabled: " + joined(without_e_stop, "; "));
}

// Called right after GameManager stopped (E.8). The app notices that on a timer, so the test waits for the buttons
// to change. How fast the warning comes is E-T6's check, not this one.
void check_no_game_manager(TestContext& t, const Params& params) {
  const auto shown = [&params] { return enabled_buttons_at(read_ui_log(params.ui_log), now_s()); };
  wait_until([&shown] { return shown() == buttons_without_game_manager(); }, params.no_game_manager_wait);
  check_buttons(t, "no GameManager: buttons", buttons_without_game_manager(), shown());
}

}  // namespace

void e_t2(TestContext& t, const BusOptions& broker) {
  const auto params = load_or_fail(t, "params.json can be used", [&t] { return read_params(t); });
  if (!params) {
    return;
  }
  const auto timeline =
      load_or_fail(t, "the fixture files can be used", [&] { return build_timeline(t, params->step_s); });
  if (!timeline || !check_messages(t, timeline->lines)) {
    return;
  }
  // A retained game/state would make GameManager restore an old game (section 5.4); an old maze would skip setup.
  AppSession session(t, broker, params->ui_log, retained_game_topics());
  if (!session.start()) {
    return;
  }
  std::unique_ptr<StationProgram> game_manager = session.start_game_manager();
  if (!check_app_sees_game_manager(t, params->ui_log)) {
    return;
  }
  check_steps(t, *timeline, play_and_watch(t, broker, *params, *timeline), params->ui_settle_s);
  game_manager.reset();
  check_no_game_manager(t, *params);
}

}  // namespace ondos::control_station::requirement_tests
