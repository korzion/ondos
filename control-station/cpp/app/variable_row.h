// The rules of one row of VariablesPanel, taken from the variable's spec alone (IF-07: "nothing is hard-coded per
// module"; E-R3): which control it gets, what the control offers, when a new spec needs a new control, and how a value
// is written for the UI log and the bus. Plain logic, no ImGui. The TypeScript VariablesTab
// (control-station/src/renderer/variablesTab.ts) is the specification.
#pragma once

#include <optional>
#include <string>
#include <string_view>

#include "app/ui_log.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// IF-07: "the app uses a default step if it's left out"; 1, as in the TypeScript app.
inline constexpr double kDefaultStep = 1.0;

// A choice list for choices, a switch for a bool, a slider for a number with min and max, a number input for any
// other number and a text input for a string.
VariableControl control_of(const msg::VariableSpecEntry& spec);

// Why the panel cannot show this variable (E.8 "Bad variables_spec": skips it and writes it to the log); empty when it
// can. Only what the Bus does not check: it drops a spec that fails the schema or names a variable the key does not
// have, but not an empty choice list or a value that is not one of the choices.
std::optional<std::string> find_spec_problem(const msg::VariableSpecEntry& spec);

// Everything but the value decides how a row looks and what it can send; a row whose layout changed is built again.
bool is_same_layout(const msg::VariableSpecEntry& a, const msg::VariableSpecEntry& b);

// The step of a slider or a number input.
double step_of(const msg::VariableSpecEntry& spec);

// How many decimals a slider shows: as many as its step has (0.05 -> 2, 1 -> 0).
int decimals_of(double step);

// A slider value rounded to its step, counted from min, and kept inside min..max. When max is not on a
// step, the last step below it is the highest value (as the TypeScript app's slider).
double snap_to_step(double value, double min, double max, double step);

// A number as the bus sends it: a whole number when the control shows no decimals, so an int variable gets 12, not
// 12.0.
Json number_value(double value, int decimals);

// A choice as its list shows it: a string as it is, a number as JavaScript writes it (2, 1.5), so the E-T5 lines are
// those of the TypeScript app.
std::string choice_text(const Json& choice);

// What the row offers, for the variable_built line (E-T5).
BuiltVariable built_variable(std::string_view key, const msg::VariableSpecEntry& spec);

// The value as the control shows it, for the variable_value line (E-T5): a choice as its text, anything else as it is.
Json logged_value(const msg::VariableSpecEntry& spec, const Json& value);

}  // namespace ondos::control_station
