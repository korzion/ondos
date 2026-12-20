// Control variables of Vision (C.7) and their vision/variables_spec (IF-07; vision/vision_variables.py).
// The rules of every variable (type, default, range, live or not, description) are those of
// shared/interfaces/variables.json (ondos/variable_rules.h); this class holds the values in use.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::vision {

// Configuration key of Vision: cs/variables/vision, vision/variables_spec (IF-03).
inline constexpr std::string_view kConfigKey = "vision";

// What apply() did, for the reply of IF-07 and for the parts that use a changed value.
struct VariablesUpdate {
  std::vector<std::string> changed;  // names whose value is different now, in the order of variables.json
  std::vector<std::string> limited;  // one text per value that was limited to its range, e.g. "gain limited to 255"
  std::string rejection;             // why nothing was applied; empty when accepted

  [[nodiscard]] bool is_rejected() const { return !rejection.empty(); }
};

// Holds the value in use of every Vision control variable; checks and clamps every change (IF-07 Checks rule).
class VisionVariables {
 public:
  // Every variable at its default.
  VisionVariables();

  // Checks, clamps and applies the values in changes, a cs/variables/vision message or the values of the variables
  // file. Names that are not Vision variables (the envelope, request_id) are skipped. A value of the wrong type rejects
  // the whole message and nothing changes (ondos::check_variable_changes).
  VariablesUpdate apply(const Json& changes);

  // The value in use; throws std::out_of_range for a name that is not a Vision variable.
  [[nodiscard]] const Json& get(std::string_view name) const;

  // Every variable as {name: value}, the format of the variables file.
  [[nodiscard]] const Json& values() const { return values_; }

  // Payload of vision/variables_spec with the values in use.
  [[nodiscard]] msg::VariablesSpec to_spec() const;

 private:
  Json values_;
};

}  // namespace ondos::vision
