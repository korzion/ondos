// Rules of the control variables (shared/interfaces/variables.json): type, default, range, step and live flag, and
// the Checks rule of IF-07 for cs/variables/<key>. Every owner of a key uses these instead of a table of its own.
// All functions throw std::invalid_argument for an unknown key.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos {

enum class VariableType { kFloat, kInt, kBool, kString };

using VariableValue = std::variant<bool, std::int64_t, double, std::string_view>;

struct VariableRule {
  std::string_view name;
  VariableType type;
  VariableValue default_value;
  double min;  // min, max and step are 0 and unused for kBool and kString
  double max;
  double step;
  bool is_live;
  std::string_view description;

  [[nodiscard]] bool has_range() const { return type == VariableType::kFloat || type == VariableType::kInt; }
};

// The variables of a key in the order of variables.json. Defined by gen.py.
const std::vector<VariableRule>& variable_rules(std::string_view key);

// Every variable of the key with its default, as {name: value}.
Json default_variables(std::string_view key);

struct VariableChanges {
  Json values = Json::object();      // {name: value} to use, limited to the range; empty when rejected
  std::vector<std::string> limited;  // one text per limited value, for the log and the reason of done
  std::string rejection;             // a value of the wrong type rejects the whole message; empty when accepted

  [[nodiscard]] bool is_rejected() const { return !rejection.empty(); }
};

// The variables in a cs/variables/<key> message. The Bus has already checked the envelope and the names. An int
// variable takes any number and rounds halves away from zero (6.5 -> 7, -6.5 -> -7; Python's round() gives 6 and -6).
// A variable with choices is only checked for its type here.
VariableChanges check_variable_changes(std::string_view key, const Json& message);

// Payload of <key>/variables_spec; a variable that is missing in `values` is reported with its default. The owner
// of a variable with choices fills them in.
msg::VariablesSpec build_variables_spec(std::string_view key, const Json& values);

}  // namespace ondos
