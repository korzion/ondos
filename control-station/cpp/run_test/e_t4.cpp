// E-T4 E-stop not confirmed (E-R2). Inputs and checks: control-station/fixtures/E-T4/README.md.
#include <algorithm>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "fixtures/pretend_platform.h"
#include "ondos/clock.h"
#include "run_test/app_session.h"
#include "run_test/e_t4_cases.h"
#include "run_test/e_tests.h"
#include "run_test/fixture_lines.h"
#include "run_test/joined.h"
#include "run_test/press_prompt.h"
#include "run_test/stand_in_loop.h"
#include "run_test/test_inputs.h"
#include "run_test/ui_log_reader.h"

namespace ondos::control_station::requirement_tests {
namespace {

namespace fs = std::filesystem;

constexpr char kEStopCommand[] = "e_stop";
constexpr char kEStopBanner[] = "e_stop_not_confirmed";  // app/top_bar.cpp
// The command must be on the bus this long after the click at the latest. How fast it is there is E-T3's check.
constexpr double kCommandWaitS = 1.0;
constexpr double kResetPhases = 2.0;  // reset_ms is split into confirmed and released

// params.json; the README says what each value means.
struct Params {
  fs::path ui_log;
  WarningLimits limits;
  double reset_s = 0.0;
  double press_timeout_s = 0.0;
};

Params read_params(const TestContext& t) {
  const Json json = t.load_json("params.json");
  Params params;
  params.ui_log = module_path(json.at("ui_log_path").get<std::string>());
  params.limits.confirm_timeout_ms = json.at("confirm_timeout_ms").get<double>();
  params.limits.early_tolerance_ms = json.at("early_tolerance_ms").get<double>();
  params.limits.late_tolerance_ms = json.at("late_tolerance_ms").get<double>();
  params.limits.watch_s = json.at("watch_s").get<double>();
  params.reset_s = json.at("reset_ms").get<double>() / kMsPerS;
  params.press_timeout_s = json.at("press_timeout_s").get<double>();
  return params;
}

void sleep_until(double moment_s) { std::this_thread::sleep_for(to_ms(std::max(0.0, moment_s - now_s()))); }

// One run of the test, while the app and the pretend platform run.
class EStopRun {
 public:
  EStopRun(TestContext& t, const Params& params, AppSession& session, StandInLoop& stand_ins, PretendPlatform& platform)
      : t_(t),
        params_(params),
        prompt_(session, params.ui_log, params.press_timeout_s),
        stand_ins_(stand_ins),
        platform_(platform) {}

  // Asks for one press of E-STOP, lets the platform answer as the case says, and checks the warning.
  void check_case(std::size_t number, std::size_t count, const EStopCase& e_stop_case) {
    const std::string name = case_name(number, e_stop_case);
    reset_platform();
    wait_out_unasked_presses();
    // A warning left on would hide this case's own warning, which the log shows only as a change.
    const bool is_left_on = is_warning_on(checked_s_);
    if (!t_.check(name + ": warning off before the press", !is_left_on,
                  is_left_on ? "still on: the live confirmation of the reset did not clear it" : "")) {
      return;
    }
    const double asked_s = now_s();
    prompt_.ask(number, count, "", kEStopCommand);
    const std::optional<Click> click = prompt_.wait_for_press(asked_s, kEStopCommand);
    if (!t_.check(name + ": E-STOP pressed", click.has_value(), click ? "" : prompt_.missing_press_detail())) {
      return;
    }
    const double watch_end_s = click->t_s + params_.limits.watch_s;
    const std::optional<double> answered_s = answer(e_stop_case, click->t_s);
    sleep_until(watch_end_s);
    if (!check_pressed_once(name, *click, watch_end_s)) {
      return;
    }
    check_command_sent(name, *click, asked_s);
    const auto changes = banner_changes(read_ui_log(params_.ui_log), kEStopBanner, click->t_s, watch_end_s);
    print_results(t_, name, check_warning(e_stop_case, click->t_s, answered_s, changes, params_.limits));
  }

 private:
  void confirm(msg::Writer writer) {
    stand_ins_.post([this, writer] { platform_.confirm(writer); });
  }

  // A real platform keeps its E-stop until clear_e_stop. Here a live confirmation clears the warning of the last case,
  // then the platform is back to is_e_stop = false. ASSUMPTION: not in the design document (rule 9, recorded in #91).
  void reset_platform() {
    confirm(msg::Writer::kBridge);
    std::this_thread::sleep_for(to_ms(params_.reset_s / kResetPhases));
    stand_ins_.post([this] { platform_.release(); });
    std::this_thread::sleep_for(to_ms(params_.reset_s / kResetPhases));
  }

  // A press the test did not ask for starts the app's timer again, and its warning would be blamed on the next case.
  // Waits until that warning is due, then resets again; repeats while more such presses come.
  // ASSUMPTION: not in the design document (rule 9, recorded in #91).
  void wait_out_unasked_presses() {
    while (true) {
      const double until_s = now_s();
      const std::vector<double> presses = presses_between(checked_s_, until_s);
      checked_s_ = until_s;
      if (presses.empty()) {
        return;
      }
      std::cout << "      E-STOP was pressed without being asked: waiting for its warning, then resetting" << std::endl;
      sleep_until(presses.back() + (params_.limits.confirm_timeout_ms + params_.limits.late_tolerance_ms) / kMsPerS);
      reset_platform();
    }
  }

  // The times of the E-STOP presses after after_s and up to until_s.
  [[nodiscard]] std::vector<double> presses_between(double after_s, double until_s) const {
    std::vector<double> times;
    for (const Click& click : clicks_between(read_ui_log(params_.ui_log), after_s, until_s)) {
      if (click.command == kEStopCommand && click.t_s > after_s) {
        times.push_back(click.t_s);
      }
    }
    return times;
  }

  [[nodiscard]] bool is_warning_on(double moment_s) const {
    const auto changes = banner_changes(read_ui_log(params_.ui_log), kEStopBanner, 0.0, moment_s);
    return !changes.empty() && changes.back().is_on;
  }

  // Confirms the E-stop as the case says; returns when it did.
  std::optional<double> answer(const EStopCase& e_stop_case, double click_s) {
    if (!e_stop_case.answer_after_ms) {
      return std::nullopt;
    }
    sleep_until(click_s + *e_stop_case.answer_after_ms / kMsPerS);
    const double answered_s = now_s();
    confirm(e_stop_case.writer);
    return answered_s;
  }

  // A second press starts the app's timer again, so the warning times of the case would mean nothing.
  bool check_pressed_once(const std::string& name, const Click& click, double watch_end_s) {
    std::vector<double> extra = presses_between(checked_s_, watch_end_s);
    extra.erase(std::remove(extra.begin(), extra.end(), click.t_s), extra.end());
    checked_s_ = watch_end_s;
    return t_.check(name + ": E-STOP pressed only once", extra.empty(),
                    extra.empty() ? ""
                                  : "pressed again at " + std::to_string(to_ms(extra.front() - click.t_s).count()) +
                                        " ms: press once per prompt, and run the test again");
  }

  // Without the command a missing warning could come from nothing being sent. It is looked for from the prompt, not
  // from the click, because the clocks of the app and the test can differ by a few ms; "pressed only once" makes sure
  // that it is this press's. ASSUMPTION: not in the design document (rule 9, recorded in #91).
  void check_command_sent(const std::string& name, const Click& click, double asked_s) {
    std::vector<std::string> others;
    for (const ReceivedCommand& command : stand_ins_.commands_between(asked_s, click.t_s + params_.limits.watch_s)) {
      const DelayResult delay = check_delay(click.t_s, command.t_recv_s, kCommandWaitS * kMsPerS);
      const Json cmd = command.message.value("cmd", Json(nullptr));
      if (cmd == kEStopCommand) {
        t_.check(name + ": e_stop command sent", delay.is_ok, delay.detail);
        return;
      }
      others.push_back(cmd.dump() + " at " + delay.detail);
    }
    t_.check(name + ": e_stop command sent", false, others.empty() ? "no cs/command" : "only " + joined(others));
  }

  TestContext& t_;
  const Params& params_;
  PressPrompt prompt_;
  StandInLoop& stand_ins_;
  PretendPlatform& platform_;
  double checked_s_ = now_s();  // the E-STOP presses up to here are accounted for
};

}  // namespace

void e_t4(TestContext& t, const BusOptions& broker) {
  const auto params = load_or_fail(t, "params.json can be used", [&t] { return read_params(t); });
  if (!params) {
    return;
  }
  const auto inputs = load_or_fail(t, "the fixture files can be used", [&t] { return load_e_stop_inputs(t); });
  if (!inputs) {
    return;
  }
  const std::vector<std::string> problems = case_problems(*inputs, params->limits);
  if (!t.check("the cases can be used", problems.empty(), joined(problems, "; ")) ||
      !check_messages(t, platform_messages(inputs->platform_state))) {
    return;
  }
  AppSession session(t, broker, params->ui_log, retained_game_topics());
  if (!session.start()) {
    return;
  }
  StandInLoop stand_ins(broker);
  PretendPlatform platform(stand_ins.loop(), broker, inputs->platform_state, inputs->rate_hz);
  platform.start();
  stand_ins.run_while([&] {
    EStopRun run(t, *params, session, stand_ins, platform);
    for (std::size_t i = 0; i < inputs->cases.size() && session.is_app_running(); ++i) {
      run.check_case(i + 1, inputs->cases.size(), inputs->cases[i]);
    }
    check_ran_to_the_end(t, session, stand_ins);
  });
}

}  // namespace ondos::control_station::requirement_tests
