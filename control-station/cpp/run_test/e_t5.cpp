// E-T5 Variables (E-R3). Inputs and checks: control-station/fixtures/E-T5/README.md.
#include <algorithm>
#include <chrono>
#include <cstddef>
#include <filesystem>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "fixtures/pretend_module.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "run_test/app_session.h"
#include "run_test/e_t5_variables.h"
#include "run_test/e_tests.h"
#include "run_test/joined.h"
#include "run_test/press_prompt.h"
#include "run_test/stand_in_loop.h"
#include "run_test/test_inputs.h"
#include "run_test/ui_log_reader.h"
#include "run_test/wait_until.h"

namespace ondos::control_station::requirement_tests {
namespace {

namespace fs = std::filesystem;

constexpr std::chrono::seconds kConnectLimit{5};

// params.json; the README says what each value means.
struct Params {
  fs::path ui_log;
  double appear_timeout_ms = 0.0;
  double settle_ms = 0.0;
  double press_timeout_s = 0.0;
};

Params read_params(const TestContext& t) {
  const Json json = t.load_json("params.json");
  Params params;
  params.ui_log = module_path(json.at("ui_log_path").get<std::string>());
  params.appear_timeout_ms = json.at("appear_timeout_ms").get<double>();
  params.settle_ms = json.at("settle_ms").get<double>();
  params.press_timeout_s = json.at("press_timeout_s").get<double>();
  return params;
}

// One run of the test, while the app and the pretend module run.
class VariablesRun {
 public:
  VariablesRun(TestContext& t, const Params& params, const VariableInputs& inputs, AppSession& session,
               StandInLoop& stand_ins, PretendModule& module)
      : t_(t), params_(params), inputs_(inputs), session_(session), stand_ins_(stand_ins), module_(module) {}

  void run() {
    if (!wait_until([this] { return stand_ins_.ask([this] { return module_.is_connected(); }); }, kConnectLimit)) {
      throw std::runtime_error("the pretend module cannot connect to the broker");
    }
    check_spec("spec", inputs_.spec, {});
    const std::size_t change_count = inputs_.cases.size() + 1;  // the cases, then one change after the changed spec
    for (std::size_t i = 0; i < inputs_.cases.size() && session_.is_app_running(); ++i) {
      const VariableCase& variable_case = inputs_.cases[i];
      check_change(variable_case_name(i + 1, variable_case), i + 1, change_count,
                   *find_variable(inputs_.spec, variable_case.variable), variable_case.answer);
    }
    if (session_.is_app_running()) {
      check_changed_spec(change_count);
    }
    const std::vector<Json> messages = messages_since(0.0);
    const std::vector<std::string> problems = change_problems(inputs_.key, messages);
    t_.check("every change is a message of its own with a request_id", !messages.empty() && problems.empty(),
             messages.empty() ? "nothing sent" : joined(problems, "; "));
    check_ran_to_the_end(t_, session_, stand_ins_);
  }

 private:
  void check_spec(const std::string& label, const Variables& spec, const Variables& old) {
    const double published_s = now_s();
    stand_ins_.ask([&] { module_.publish_spec(spec); });
    std::this_thread::sleep_for(to_ms(params_.appear_timeout_ms / kMsPerS));
    print_results(t_, label, check_spec_shown(lines(), spec, old, published_s, params_.appear_timeout_ms));
  }

  void check_changed_spec(std::size_t change_count) {
    const double published_s = now_s();
    check_spec("changed spec", inputs_.changed_spec, inputs_.spec);
    const Variable& variable = *variable_to_change_after(inputs_.spec, inputs_.changed_spec);
    check_change("after the changed spec (" + variable.name + ")", change_count, change_count, variable, {});
    // A value set for the old spec (a choice of a variable that is now a number, a number outside its new limits, a
    // variable left out) must not go out any more (#78).
    const std::vector<Json> messages = messages_since(published_s);
    const std::vector<std::string> problems = stale_values(inputs_.changed_spec, messages);
    t_.check("after the changed spec: no value from the old spec sent", !messages.empty() && problems.empty(),
             messages.empty() ? "nothing sent" : joined(problems, "; "));
  }

  // E-R3 for one change of a person: the app sends the value that was set, and the panel ends on the value the module
  // reports.
  void check_change(const std::string& label, std::size_t number, std::size_t count, const Variable& variable,
                    const ModuleAnswer& answer) {
    stand_ins_.ask([&] { module_.set_answer(variable.name, answer); });
    const double asked_s = now_s();
    print_prompt(number, count,
                 "in the Variables panel, " + change_request(variable, reported_value(variable.name), answer) +
                     ", then wait");
    const std::optional<ShownValue> change = wait_for_change(variable.name, answer, asked_s);
    if (!t_.check(label + ": changed", change.has_value(), change ? "" : missing_change_detail())) {
      return;
    }
    Json sent;
    for (const Json& message : messages_since(asked_s)) {
      sent = message.value(variable.name, sent);
    }
    t_.check(label + ": app sent the value that was set", is_same_value(change->value, sent),
             "set " + change->value.dump() + ", sent " + (sent.is_null() ? "nothing" : sent.dump()));
    const CheckResult shown = check_module_value_shown(lines(), *change, reported_value(variable.name));
    t_.check(label + ": " + shown.name, shown.is_ok, shown.detail);
  }

  // The person's last change of the variable, once they have left it alone for settle_ms; no value if they did not
  // change it within press_timeout_s or the app closed. A change of another variable is reported and skipped. With a
  // fixed answer a change to that same value does not count: the panel would show it whatever the app does.
  // ASSUMPTION: not in the design document (rule 9, recorded in #92).
  std::optional<ShownValue> wait_for_change(const std::string& name, const ModuleAnswer& answer, double asked_s) {
    std::optional<ShownValue> last;
    std::size_t seen = 0;
    double deadline_s = now_s() + params_.press_timeout_s;
    while (session_.is_app_running()) {
      const std::vector<ShownValue> changes = changes_by_person(asked_s);
      for (; seen < changes.size(); ++seen) {
        if (changes[seen].name == name) {
          last = changes[seen];
          deadline_s = last->t_s + params_.press_timeout_s;
        } else {
          std::cout << "      that was " << changes[seen].name << ", still waiting for " << name << std::endl;
        }
      }
      if (last && now_s() >= last->t_s + params_.settle_ms / kMsPerS) {
        if (answer.kind != ModuleAnswer::Kind::kFixed || !is_same_value(last->value, answer.fixed_value)) {
          std::cout << "      OK, set to " << last->value.dump() << std::endl;
          return last;
        }
        std::cout << "      " << last->value.dump() << " is what the module answers: set another value" << std::endl;
        last.reset();
      }
      if (!last && now_s() > deadline_s) {
        return std::nullopt;
      }
      std::this_thread::sleep_for(kWaitPollPeriod);
    }
    return std::nullopt;
  }

  [[nodiscard]] std::string missing_change_detail() {
    return session_.is_app_running() ? "not changed within " + short_text(params_.press_timeout_s) + " s"
                                     : "the app closed";
  }

  [[nodiscard]] std::vector<Json> lines() const { return variable_lines(read_ui_log(params_.ui_log), inputs_.key); }

  [[nodiscard]] std::vector<ShownValue> changes_by_person(double after_s) const {
    std::vector<ShownValue> changes = value_changes(lines());
    changes.erase(std::remove_if(changes.begin(), changes.end(),
                                 [after_s](const ShownValue& change) {
                                   return !change.is_by_user || change.t_s <= after_s;
                                 }),
                  changes.end());
    return changes;
  }

  [[nodiscard]] Json reported_value(const std::string& name) {
    return stand_ins_.ask([&] { return module_.value(name); });
  }

  // The app's cs/variables/<key> messages that arrived from start_s on.
  [[nodiscard]] std::vector<Json> messages_since(double start_s) {
    return stand_ins_.ask([&] {
      std::vector<Json> messages;
      for (const PretendModule::ReceivedChange& change : module_.changes()) {
        if (change.t_recv_s >= start_s) {
          messages.push_back(change.message);
        }
      }
      return messages;
    });
  }

  TestContext& t_;
  const Params& params_;
  const VariableInputs& inputs_;
  AppSession& session_;
  StandInLoop& stand_ins_;
  PretendModule& module_;
};

}  // namespace

void e_t5(TestContext& t, const BusOptions& broker) {
  const auto params = load_or_fail(t, "params.json can be used", [&t] { return read_params(t); });
  if (!params) {
    return;
  }
  const auto inputs = load_or_fail(t, "the fixture files can be used", [&t] { return load_variable_inputs(t); });
  if (!inputs) {
    return;
  }
  const std::vector<std::string> problems = variable_input_problems(*inputs, params->settle_ms);
  if (!t.check("the spec files and the cases can be used", problems.empty(), joined(problems, "; "))) {
    return;
  }
  AppSession session(t, broker, params->ui_log,
                     {topics::variables_spec(inputs->key), topics::cs_variables(inputs->key)});
  if (!session.start()) {
    return;
  }
  StandInLoop stand_ins(broker);
  PretendModule module(stand_ins.loop(), broker, inputs->key);
  module.start();
  stand_ins.run_while([&] { VariablesRun(t, *params, *inputs, session, stand_ins, module).run(); });
}

}  // namespace ondos::control_station::requirement_tests
