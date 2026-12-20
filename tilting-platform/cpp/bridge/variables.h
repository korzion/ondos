// The control variables of A.7 (platform) and B.7 (glove), which the bridge keeps for the Control Station (IF-07):
// their values, the checks of the IF-07 Checks rule, the spec and the Settings packet. Type, range, default and
// description of each come from the shared rules (ondos/variable_rules.h, shared/interfaces/variables.json).
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>

#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos_packets.h"

namespace ondos::bridge {

inline constexpr std::string_view kPlatformKey = "platform";
inline constexpr std::string_view kGloveKey = "glove";
inline constexpr std::size_t kVariableCount = 7;  // the platform and the glove variables together

// What update() did, for the log, the Settings and the reply of IF-07.
struct VariablesUpdate {
  bool is_changed = false;   // a stored value is different now
  bool is_accepted = false;  // at least one value was taken, also the same as before or after a limit
  std::string text;          // what was limited or refused, each with its variable name, joined with "; "
};

class Variables {
 public:
  // Every variable at its default.
  Variables();

  // Applies the values in changes (an object with the variable names of the key; other names are ignored).
  // A number out of range is clamped; a wrong type, a NaN or an infinity is refused; both are logged (IF-07).
  VariablesUpdate update(std::string_view key, const Json& changes);

  // IF-07 variables_spec of the key with the values in use.
  [[nodiscard]] msg::VariablesSpec spec(std::string_view key) const;

  // The Settings packet with the values of both keys.
  [[nodiscard]] serial::Settings settings() const;

  // {"platform": {name: value, ...}, "glove": {...}}, the format of the variables file.
  [[nodiscard]] Json to_json() const;

 private:
  std::array<double, kVariableCount> values_;  // a switch is 0 or 1, a whole number is a whole double
};

}  // namespace ondos::bridge
