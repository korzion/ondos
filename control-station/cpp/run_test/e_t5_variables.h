// The made-up module of E-T5 (fixtures/E-T5/, see its README) and the rules for what the Variables panel shows and
// sends. No bus and no window here, so the unit tests cover it.
//
// ASSUMPTION: the made-up module uses an existing key and its variable names from variables.json, because the shared
// bus drops a key or a name it does not know (rule 9, recorded in #92). Everything else in the spec is made up.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "fixtures/pretend_module.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"
#include "run_test/check_result.h"

namespace ondos::control_station::requirement_tests {

using Variable = msg::VariableSpecEntry;
using Variables = std::vector<Variable>;

struct VariableCase {
  std::string variable;  // the one the person changes
  ModuleAnswer answer;
};

struct VariableInputs {
  std::string key;
  Variables spec;
  Variables changed_spec;
  std::vector<VariableCase> cases;
};

// A change of a value on screen, from the UI log.
struct ShownValue {
  double t_s = 0.0;
  std::string name;
  bool is_by_user = false;  // set by the person; otherwise shown by the app
  Json value;               // a choice as its text
};

// Throws std::exception (what is wrong, for the person who edited the files) if the files cannot be used.
VariableInputs load_variable_inputs(const TestContext& t);

// Edits the test cannot run, named before the app is started. settle_ms is the time from a change to the check.
std::vector<std::string> variable_input_problems(const VariableInputs& inputs, double settle_ms);

// The control IF-07 asks for, by its name in the UI log: "choice", "switch" for a bool, "slider" for a number. Typed in
// here, not taken from the app, so the app is not checked against itself. Empty for a variable E-T5 cannot use.
std::string control_of_variable(const Variable& variable);

// A choice as the app writes it: 1.0 is "1".
std::string option_text(const Json& choice);

// A switch shows true or false, a slider a number, a choice its text.
bool is_same_value(const Json& shown, const Json& expected);

// The lines of the UI log about the variables of a key.
std::vector<Json> variable_lines(const std::vector<Json>& log, const std::string& key);

// The changes of the values on screen, in order.
std::vector<ShownValue> value_changes(const std::vector<Json>& lines);

// E-R3 after a spec was published: within appear_timeout_ms a control of the right kind for every variable, showing the
// module's value, built again only if something but the value changed; and no row for a variable that is not in the
// spec.
std::vector<CheckResult> check_spec_shown(const std::vector<Json>& lines, const Variables& spec, const Variables& old,
                                          double published_s, double appear_timeout_ms);

// E-R3 after a person's change: the panel shows the value the module reports. It must be the app that shows it: the
// person's own value on screen proves nothing.
CheckResult check_module_value_shown(const std::vector<Json>& lines, const ShownValue& change, const Json& reported);

// The variables in a cs/variables/<key> message, without the envelope and the request_id.
Json changed_values(const Json& message);

// What is wrong with the app's cs/variables/<key> messages by IF-07: they carry one change each, with a request_id of
// their own.
std::vector<std::string> change_problems(const std::string& key, const std::vector<Json>& messages);

// The values the changed spec no longer allows: a variable left out, a wrong type, a choice not in the list, or a
// number outside min..max. Steps are not checked: the module checks them.
std::vector<std::string> stale_values(const Variables& changed_spec, const std::vector<Json>& messages);

// The variable the person changes after the changed spec: the first one that keeps its control. One whose control
// changed would hide its own old value, since the person's new value replaces it.
const Variable* variable_to_change_after(const Variables& spec, const Variables& changed_spec);

const Variable* find_variable(const Variables& variables, const std::string& name);

// "case 3 (vibration_intensity_pct, module answers 25)", for the PASS/FAIL lines.
std::string variable_case_name(std::size_t number, const VariableCase& variable_case);

// What the person must do. With a fixed answer they must set another value, so that the answer can be told from it.
std::string change_request(const Variable& variable, const Json& current, const ModuleAnswer& answer);

}  // namespace ondos::control_station::requirement_tests
