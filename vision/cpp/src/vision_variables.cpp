#include "ondos/vision/vision_variables.h"

#include <stdexcept>
#include <string>
#include <utility>

#include "ondos/variable_rules.h"

namespace ondos::vision {

VisionVariables::VisionVariables() : values_(default_variables(kConfigKey)) {}

VariablesUpdate VisionVariables::apply(const Json& changes) {
  VariableChanges checked = check_variable_changes(kConfigKey, changes);
  VariablesUpdate update;
  update.limited = std::move(checked.limited);
  update.rejection = std::move(checked.rejection);
  for (const VariableRule& rule : variable_rules(kConfigKey)) {
    const std::string name(rule.name);
    const auto value = checked.values.find(name);
    if (value == checked.values.end() || *value == values_.at(name)) {
      continue;
    }
    values_[name] = *value;
    update.changed.push_back(name);
  }
  return update;
}

const Json& VisionVariables::get(std::string_view name) const {
  const auto value = values_.find(name);
  if (value == values_.end()) {
    throw std::out_of_range(std::string(name) + " is not a Vision variable");
  }
  return *value;
}

msg::VariablesSpec VisionVariables::to_spec() const { return build_variables_spec(kConfigKey, values_); }

}  // namespace ondos::vision
