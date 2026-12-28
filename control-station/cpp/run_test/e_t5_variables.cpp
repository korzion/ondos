#include "run_test/e_t5_variables.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <set>
#include <stdexcept>

#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "run_test/command_timing.h"
#include "run_test/request_ids.h"
#include "run_test/test_inputs.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr char kSpecFile[] = "spec.json";
constexpr char kChangedSpecFile[] = "changed_spec.json";
constexpr char kCasesFile[] = "cases.json";
constexpr char kApplyAnswer[] = "apply";
constexpr char kNoAnswer[] = "none";
constexpr char kSwitch[] = "switch";
constexpr char kChoice[] = "choice";
constexpr char kSlider[] = "slider";
constexpr char kAppProgram[] = "cs_app";
constexpr double kAnswerMarginMs = 500.0;  // from a module's answer to the check of the panel
constexpr double kNumberTolerance = 1e-9;  // far above the error of a double, far below any step

Variables read_spec(const Json& file, const std::string& file_name, const std::string& key) {
  Json message{{"timestamp_s", now_s()},
               {"seq", 0},
               {"version", MessageTraits<msg::VariablesSpec>::version},
               {"writer", config_key_owner(key)},
               {"variables", file.at("variables")}};
  CheckLog log;
  if (!check_message(topics::variables_spec(key), message, log)) {
    throw std::runtime_error(file_name + ": " + log.rejection);
  }
  const auto spec = parse_message<msg::VariablesSpec>(message, log);
  if (!spec) {
    throw std::runtime_error(file_name + ": " + log.rejection);
  }
  return spec->variables;
}

VariableCase read_case(const Json& entry) {
  VariableCase variable_case;
  variable_case.variable = entry.at("variable").get<std::string>();
  const Json& answer = entry.at("answer");
  if (answer == kNoAnswer) {
    variable_case.answer.kind = ModuleAnswer::Kind::kNone;
  } else if (answer != kApplyAnswer) {
    variable_case.answer.kind = ModuleAnswer::Kind::kFixed;
    variable_case.answer.fixed_value = answer;
  }
  variable_case.answer.delay =
      std::chrono::milliseconds(std::llround(entry.value("answer_after_ms", 0.0)));
  return variable_case;
}

// Why the value cannot be one of the variable, apart from the slider's steps; empty if it can.
std::string fit_problem(const Variable& variable, const Json& value) {
  const std::string control = control_of_variable(variable);
  if (control == kChoice) {
    const std::vector<Json>& choices = *variable.choices;
    return std::find(choices.begin(), choices.end(), value) != choices.end() ? "" : "is not one of the choices";
  }
  if (control == kSwitch) {
    return value.is_boolean() ? "" : "is not true or false";
  }
  if (!value.is_number()) {
    return "is not a number";
  }
  const auto number = value.get<double>();
  return number >= *variable.min && number <= *variable.max
             ? ""
             : "is outside " + short_text(*variable.min) + ".." + short_text(*variable.max);
}

// Why the control cannot show the value; empty if it can.
std::string value_problem(const Variable& variable, const Json& value) {
  const std::string problem = fit_problem(variable, value);
  if (!problem.empty() || control_of_variable(variable) != kSlider || !variable.step) {
    return problem;
  }
  const double steps = (value.get<double>() - *variable.min) / *variable.step;
  return std::abs(steps - std::round(steps)) < kNumberTolerance ? "" : "is not on the slider's steps";
}

// What IF-07 and the test need of one variable beyond its schema; empty if it can be used.
std::string variable_problem(const Variable& variable) {
  const std::string control = control_of_variable(variable);
  if (control.empty()) {
    return "needs to be a number with min and max, a bool or a choice";
  }
  if (control == kSlider && *variable.min >= *variable.max) {
    return "min must be below max";
  }
  if (control == kSlider && variable.step && *variable.step <= 0.0) {
    return "step must be above 0";
  }
  if (control != kSlider && (variable.min || variable.max)) {
    return "min and max must be null for a " + control;
  }
  const std::string problem = value_problem(variable, variable.value);
  if (!problem.empty()) {
    return "value " + variable.value.dump() + " " + problem;
  }
  const std::string default_problem = value_problem(variable, variable.default_value);
  return default_problem.empty() ? "" : "default " + variable.default_value.dump() + " " + default_problem;
}

void add_spec_problems(const Variables& spec, const std::string& file, std::vector<std::string>& problems) {
  std::set<std::string> names;
  for (const Variable& variable : spec) {
    const std::string problem = names.insert(variable.name).second ? variable_problem(variable) : "is listed twice";
    if (!problem.empty()) {
      problems.push_back(file + ": " + variable.name + ": " + problem);
    }
  }
}

std::string case_problem(const VariableCase& variable_case, const Variables& spec, double settle_ms) {
  const Variable* variable = find_variable(spec, variable_case.variable);
  if (variable == nullptr) {
    return variable_case.variable + " is not in " + kSpecFile;
  }
  const ModuleAnswer& answer = variable_case.answer;
  if (answer.kind == ModuleAnswer::Kind::kFixed) {
    const std::string problem = value_problem(*variable, answer.fixed_value);
    if (!problem.empty()) {
      return "answer must be \"apply\", \"none\" or a value of " + variable->name + ", and " +
             answer.fixed_value.dump() + " " + problem;
    }
  }
  const auto delay_ms = static_cast<double>(answer.delay.count());
  if (delay_ms < 0.0 || delay_ms + kAnswerMarginMs > settle_ms) {
    return "answer_after_ms must be at least 0 and " + short_text(kAnswerMarginMs) + " ms shorter than settle_ms";
  }
  return "";
}

// What a row offers, in the UI log's terms: everything but the kind of control and the value.
Json offered(const Variable& variable) {
  const bool is_slider = control_of_variable(variable) == kSlider;
  Json fields{{"min", is_slider ? Json(*variable.min) : Json(nullptr)},
              {"max", is_slider ? Json(*variable.max) : Json(nullptr)},
              {"choices", nullptr},
              {"is_live", variable.is_live},
              {"description", variable.description}};
  if (!is_slider || variable.step) {  // a slider without a step may use any step (IF-07)
    fields["step"] = is_slider ? Json(*variable.step) : Json(nullptr);
  }
  if (variable.choices) {
    fields["choices"] = Json::array();
    for (const Json& choice : *variable.choices) {
      fields["choices"].push_back(option_text(choice));
    }
  }
  return fields;
}

bool is_same_layout(const Variable& variable, const Variable& old) {
  return control_of_variable(variable) == control_of_variable(old) && offered(variable) == offered(old);
}

const Json* last_line(const std::vector<Json>& lines, const std::string& kind, const std::string& name, double from_s,
                      double until_s) {
  const Json* last = nullptr;
  for (const Json& line : lines) {
    const double t_s = line.at("t_s").get<double>();
    if (line.at("kind") == kind && line.at("name") == name && t_s >= from_s && t_s <= until_s) {
      last = &line;
    }
  }
  return last;
}

// The value the variable's control showed at a moment; null when it had no row or a new row showed nothing yet.
Json shown_at(const std::vector<Json>& lines, const std::string& name, double moment_s) {
  Json shown;
  for (const Json& line : lines) {
    if (line.at("name") == name && line.at("t_s").get<double>() <= moment_s) {
      shown = line.at("kind") == "variable_value" ? line.at("value") : Json(nullptr);
    }
  }
  return shown;
}

// The row of a variable whose layout is new: the right control, offering what the spec says.
std::vector<CheckResult> check_new_row(const Variable& variable, const Json* built, double published_s) {
  const std::string control = control_of_variable(variable);
  const std::string appears = variable.name + " appears as a " + control;
  if (built == nullptr) {
    return {{appears, false, "no row built in time"}};
  }
  if (built->at("control") != control) {
    return {{appears, false, "a " + built->at("control").get<std::string>() + " was built"}};
  }
  std::string differences;
  const Json expected = offered(variable);
  for (const auto& [field, wanted] : expected.items()) {
    const Json got = built->value(field, Json(nullptr));
    if (got != wanted) {
      differences += (differences.empty() ? "" : "; ") + field + " is " + got.dump() + ", spec says " + wanted.dump();
    }
  }
  const double delay_ms = std::round((built->at("t_s").get<double>() - published_s) * kMsPerS);
  return {{appears, true, "built after " + short_text(delay_ms) + " ms"},
          {variable.name + " offers what the spec says", differences.empty(), differences}};
}

std::string answer_text(const ModuleAnswer& answer) {
  if (answer.kind == ModuleAnswer::Kind::kNone) {
    return "no answer";
  }
  const std::string text = answer.kind == ModuleAnswer::Kind::kApply ? "module applies it"
                                                                     : "module answers " + answer.fixed_value.dump();
  return answer.delay.count() == 0 ? text : text + " after " + std::to_string(answer.delay.count()) + " ms";
}

std::string on_off(bool is_on) { return is_on ? "on" : "off"; }

}  // namespace

VariableInputs load_variable_inputs(const TestContext& t) {
  VariableInputs inputs;
  const Json spec = t.load_json(kSpecFile);
  inputs.key = spec.at("key").get<std::string>();
  if (!is_config_key(inputs.key) || config_key_owner(inputs.key) == kAppProgram) {
    throw std::runtime_error(std::string(kSpecFile) + ": key " + inputs.key + " is not the key of another module");
  }
  inputs.spec = read_spec(spec, kSpecFile, inputs.key);
  inputs.changed_spec = read_spec(t.load_json(kChangedSpecFile), kChangedSpecFile, inputs.key);
  const Json cases = t.load_json(kCasesFile);
  for (const Json& entry : cases.at("cases")) {
    inputs.cases.push_back(read_case(entry));
  }
  return inputs;
}

std::vector<std::string> variable_input_problems(const VariableInputs& inputs, double settle_ms) {
  std::vector<std::string> problems;
  add_spec_problems(inputs.spec, kSpecFile, problems);
  add_spec_problems(inputs.changed_spec, kChangedSpecFile, problems);
  if (!problems.empty()) {
    return problems;
  }
  for (const std::string control : {kSlider, kSwitch, kChoice}) {
    const bool has_control = std::any_of(inputs.spec.begin(), inputs.spec.end(), [&control](const Variable& variable) {
      return control_of_variable(variable) == control;
    });
    if (!has_control) {
      problems.push_back(std::string(kSpecFile) + ": needs a number, a bool and a choice; there is no " + control);
    }
  }
  if (variable_to_change_after(inputs.spec, inputs.changed_spec) == nullptr) {
    problems.push_back(std::string(kChangedSpecFile) +
                       ": needs a variable that keeps its control, for the person to change");
  }
  for (std::size_t i = 0; i < inputs.cases.size(); ++i) {
    const std::string problem = case_problem(inputs.cases[i], inputs.spec, settle_ms);
    if (!problem.empty()) {
      problems.push_back("case " + std::to_string(i + 1) + ": " + problem);
    }
  }
  // The app waits this long for a reply before it shows the module's value again (IF-07).
  const double shortest_ms = constants::kCommandReplyTimeoutMs + kAnswerMarginMs;
  if (settle_ms < shortest_ms) {
    problems.push_back("settle_ms must be at least " + short_text(shortest_ms) + ": the app waits " +
                       std::to_string(constants::kCommandReplyTimeoutMs) + " ms for a reply");
  }
  return problems;
}

std::string control_of_variable(const Variable& variable) {
  if (variable.choices) {
    return variable.choices->empty() ? "" : kChoice;
  }
  if (variable.value.is_boolean()) {
    return kSwitch;
  }
  return variable.value.is_number() && variable.min && variable.max ? kSlider : "";
}

std::string option_text(const Json& choice) {
  if (choice.is_string()) {
    return choice.get<std::string>();
  }
  if (choice.is_number_float() && choice.get<double>() == std::floor(choice.get<double>())) {
    return std::to_string(static_cast<std::int64_t>(choice.get<double>()));
  }
  return choice.dump();
}

bool is_same_value(const Json& shown, const Json& expected) {
  if (shown.is_number() && expected.is_number()) {
    return std::abs(shown.get<double>() - expected.get<double>()) < kNumberTolerance;
  }
  if (shown.is_boolean() || expected.is_boolean()) {
    return shown == expected;
  }
  return !shown.is_null() && !expected.is_null() && option_text(shown) == option_text(expected);
}

std::vector<Json> variable_lines(const std::vector<Json>& log, const std::string& key) {
  std::vector<Json> lines;
  for (const Json& line : log) {
    if (line.at("kind").get<std::string>().rfind("variable_", 0) == 0 && line.at("key") == key) {
      lines.push_back(line);
    }
  }
  return lines;
}

std::vector<ShownValue> value_changes(const std::vector<Json>& lines) {
  std::vector<ShownValue> changes;
  for (const Json& line : lines) {
    if (line.at("kind") == "variable_value") {
      changes.push_back({line.at("t_s").get<double>(), line.at("name").get<std::string>(), line.at("by") == "user",
                         line.at("value")});
    }
  }
  return changes;
}

std::vector<CheckResult> check_spec_shown(const std::vector<Json>& lines, const Variables& spec, const Variables& old,
                                          double published_s, double appear_timeout_ms) {
  // The app's clock can be a little behind the test's, and rows come a few ms after the spec.
  const double from_s = published_s - kClockDifferenceMs / kMsPerS;
  const double until_s = published_s + appear_timeout_ms / kMsPerS;
  std::vector<CheckResult> results;
  for (const Variable& variable : spec) {
    const Json* built = last_line(lines, "variable_built", variable.name, from_s, until_s);
    const Variable* before = find_variable(old, variable.name);
    if (before != nullptr && is_same_layout(variable, *before)) {
      results.push_back({variable.name + " keeps its row (same layout)", built == nullptr,
                         built == nullptr ? "" : "built again although nothing but the value changed"});
    } else {
      const std::vector<CheckResult> row = check_new_row(variable, built, published_s);
      results.insert(results.end(), row.begin(), row.end());
    }
    const Json shown = shown_at(lines, variable.name, until_s);
    results.push_back({variable.name + " shows the module's value " + variable.value.dump(),
                       is_same_value(shown, variable.value), "shows " + shown.dump()});
  }
  for (const Variable& variable : old) {
    if (find_variable(spec, variable.name) == nullptr) {
      const bool is_removed = last_line(lines, "variable_removed", variable.name, from_s, until_s) != nullptr;
      results.push_back({variable.name + " (not in the spec) has no row", is_removed,
                         is_removed ? "" : "its row is still there"});
    }
  }
  std::set<std::string> unknown;
  for (const Json& line : lines) {
    const auto name = line.at("name").get<std::string>();
    if (find_variable(spec, name) == nullptr && find_variable(old, name) == nullptr) {
      unknown.insert(name);
    }
  }
  for (const std::string& name : unknown) {
    results.push_back({"no row for " + name + " (not in the spec)", false, "the app logged one"});
  }
  return results;
}

CheckResult check_module_value_shown(const std::vector<Json>& lines, const ShownValue& change, const Json& reported) {
  const std::string name = "panel shows the module's value";
  std::optional<ShownValue> last;
  for (const ShownValue& shown : value_changes(lines)) {
    if (shown.name == change.name && shown.t_s >= change.t_s) {
      last = shown;
    }
  }
  if (!last || last->is_by_user) {
    return {name, false,
            "still shows what the person set, " + change.value.dump() + "; module reports " + reported.dump()};
  }
  return {name, is_same_value(last->value, reported),
          "shows " + last->value.dump() + ", module reports " + reported.dump() + ", person set " +
              change.value.dump()};
}

Json changed_values(const Json& message) {
  Json values = message;
  for (const char* field : {"timestamp_s", "seq", "version", "writer", "request_id"}) {
    values.erase(field);
  }
  return values;
}

std::vector<std::string> change_problems(const std::string& key, const std::vector<Json>& messages) {
  std::set<std::string> problems;
  for (const Json& message : messages) {
    const Json values = changed_values(message);
    if (values.size() != 1) {
      problems.insert(std::to_string(values.size()) + " changes in one message: " + values.dump());
    }
    if (!message.value("request_id", Json(nullptr)).is_string()) {
      problems.insert("no request_id with " + values.dump());
    }
    Json checked = message;
    CheckLog log;
    if (!check_message(topics::cs_variables(key), checked, log)) {
      problems.insert(log.rejection);
    }
  }
  for (const std::string& id : repeated_request_ids(messages)) {
    problems.insert("request_id " + id + " used twice");
  }
  return {problems.begin(), problems.end()};
}

std::vector<std::string> stale_values(const Variables& changed_spec, const std::vector<Json>& messages) {
  std::set<std::string> problems;
  for (const Json& message : messages) {
    const Json values = changed_values(message);
    for (const auto& [name, value] : values.items()) {
      const Variable* variable = find_variable(changed_spec, name);
      const std::string problem = variable == nullptr ? "is not in the changed spec" : fit_problem(*variable, value);
      if (!problem.empty()) {
        problems.insert(name + " " + value.dump() + " " + problem);
      }
    }
  }
  return {problems.begin(), problems.end()};
}

const Variable* variable_to_change_after(const Variables& spec, const Variables& changed_spec) {
  for (const Variable& variable : changed_spec) {
    const Variable* before = find_variable(spec, variable.name);
    if (before != nullptr && control_of_variable(*before) == control_of_variable(variable)) {
      return &variable;
    }
  }
  return nullptr;
}

const Variable* find_variable(const Variables& variables, const std::string& name) {
  const auto found = std::find_if(variables.begin(), variables.end(),
                                  [&name](const Variable& variable) { return variable.name == name; });
  return found == variables.end() ? nullptr : &*found;
}

std::string variable_case_name(std::size_t number, const VariableCase& variable_case) {
  return "case " + std::to_string(number) + " (" + variable_case.variable + ", " + answer_text(variable_case.answer) +
         ")";
}

std::string change_request(const Variable& variable, const Json& current, const ModuleAnswer& answer) {
  const std::string control = control_of_variable(variable);
  const bool is_fixed = answer.kind == ModuleAnswer::Kind::kFixed;
  if (control == kSwitch) {
    const bool is_on = current.get<bool>();
    const bool target = is_fixed ? !answer.fixed_value.get<bool>() : !is_on;
    return "switch " + variable.name + " " + (target == is_on ? on_off(!is_on) + " and back " : "") + on_off(target);
  }
  const std::string now = "(now " + option_text(current) + ")";
  if (control == kChoice) {
    return "pick another " + variable.name + " " + now +
           (is_fixed ? ", not " + option_text(answer.fixed_value) : "");
  }
  return "move the " + variable.name + " slider " + now +
         (is_fixed ? " to anything but " + option_text(answer.fixed_value) : "") + " and let go";
}

}  // namespace ondos::control_station::requirement_tests
