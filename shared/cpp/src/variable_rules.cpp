#include "ondos/variable_rules.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace ondos {
namespace {

Json default_json(const VariableRule& rule) {
  return std::visit([](const auto& value) { return Json(value); }, rule.default_value);
}

bool has_right_type(const VariableRule& rule, const Json& value) {
  switch (rule.type) {
    case VariableType::kBool:
      return value.is_boolean();
    case VariableType::kString:
      return value.is_string();
    case VariableType::kFloat:
    case VariableType::kInt:
      return value.is_number() && std::isfinite(value.get<double>());
  }
  return false;
}

std::string_view type_text(const VariableRule& rule) {
  switch (rule.type) {
    case VariableType::kBool:
      return "true or false";
    case VariableType::kString:
      return "a text";
    case VariableType::kFloat:
    case VariableType::kInt:
      break;
  }
  return "a number";
}

// A value of the rule's number type, inside its range.
Json limited_number(const VariableRule& rule, double number) {
  const double limited = std::clamp(number, rule.min, rule.max);
  if (rule.type == VariableType::kInt) {
    return static_cast<std::int64_t>(std::llround(limited));
  }
  return limited;
}

}  // namespace

Json default_variables(std::string_view key) {
  Json values = Json::object();
  for (const VariableRule& rule : variable_rules(key)) {
    values[std::string(rule.name)] = default_json(rule);
  }
  return values;
}

VariableChanges check_variable_changes(std::string_view key, const Json& message) {
  VariableChanges changes;
  for (const VariableRule& rule : variable_rules(key)) {
    const auto found = message.find(rule.name);
    if (found == message.end()) {
      continue;
    }
    const std::string name(rule.name);
    if (!has_right_type(rule, *found)) {
      VariableChanges rejected;
      rejected.rejection = name + " must be " + std::string(type_text(rule));
      return rejected;
    }
    if (!rule.has_range()) {
      changes.values[name] = *found;
      continue;
    }
    const double number = found->get<double>();
    const Json value = limited_number(rule, number);
    if (number < rule.min || number > rule.max) {
      changes.limited.push_back(name + " limited to " + value.dump());
    }
    changes.values[name] = value;
  }
  return changes;
}

msg::VariablesSpec build_variables_spec(std::string_view key, const Json& values) {
  msg::VariablesSpec spec;
  for (const VariableRule& rule : variable_rules(key)) {
    msg::VariableSpecEntry entry;
    entry.name = std::string(rule.name);
    entry.default_value = default_json(rule);
    const auto found = values.find(rule.name);
    entry.value = found == values.end() ? entry.default_value : *found;
    if (rule.has_range()) {
      entry.min = rule.min;
      entry.max = rule.max;
      entry.step = rule.step;
    }
    entry.is_live = rule.is_live;
    entry.description = std::string(rule.description);
    spec.variables.push_back(std::move(entry));
  }
  return spec;
}

}  // namespace ondos
