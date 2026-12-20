#include "variables.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

#include "log.h"
#include "ondos/variable_rules.h"

namespace ondos::bridge {
namespace {

// A variable of the bridge: its key and its rule from the shared rules (shared/interfaces/variables.json, fix 5).
struct Definition {
  std::string_view key;
  VariableRule rule;
};

// The position of a variable is its index in Variables::values_: the platform variables, then the glove variables,
// in the order of variables.json. settings() reads them by this index.
enum Index : std::size_t {
  kMaxTiltDeg,
  kMaxTiltSpeedDegS,
  kGloveGain,
  kGloveDeadzoneDeg,
  kIsVibrationEnabled,
  kVibrationIntensityPct,
  kFilterStrength,
};

static_assert(kFilterStrength + 1 == kVariableCount, "one index per variable");

// The names in the order of Index, the fields of the Settings packet (IF-02). If variables.json adds, removes or
// moves a platform or glove variable, the bridge stops at start instead of filling the wrong field.
constexpr std::array<std::string_view, kVariableCount> kSettingsNames = {
    "max_tilt_deg",         "max_tilt_speed_deg_s",    "glove_gain",      "glove_deadzone_deg",
    "is_vibration_enabled", "vibration_intensity_pct", "filter_strength",
};

// TODO: filter_strength default and range are not final; confirm with the glove team (B), see #28 and #391.

double default_of(const VariableRule& rule) {
  if (const auto* number = std::get_if<double>(&rule.default_value)) {
    return *number;
  }
  if (const auto* whole = std::get_if<std::int64_t>(&rule.default_value)) {
    return static_cast<double>(*whole);
  }
  if (const auto* is_on = std::get_if<bool>(&rule.default_value)) {
    return *is_on ? 1.0 : 0.0;
  }
  throw std::logic_error("the bridge has no text variable: " + std::string(rule.name));
}

std::vector<Definition> read_definitions() {
  std::vector<Definition> definitions;
  for (const std::string_view key : {kPlatformKey, kGloveKey}) {
    for (const VariableRule& rule : variable_rules(key)) {
      definitions.push_back({key, rule});
    }
  }
  if (definitions.size() != kVariableCount) {
    throw std::logic_error("the shared rules have " + std::to_string(definitions.size()) +
                           " platform and glove variables, the Settings packet has " + std::to_string(kVariableCount));
  }
  for (std::size_t i = 0; i < kVariableCount; ++i) {
    if (definitions[i].rule.name != kSettingsNames[i] || definitions[i].rule.type == VariableType::kString) {
      throw std::logic_error("the shared rules do not match the Settings packet at " + std::string(kSettingsNames[i]));
    }
  }
  return definitions;
}

// Built once from the shared rules.
const std::vector<Definition>& definitions() {
  static const std::vector<Definition> all = read_definitions();
  return all;
}

// 20 or 20.5, not 20.000000. A stream also prints a very large number, which a cast to an integer cannot.
std::string format_number(double value) {
  std::ostringstream text;
  text << std::setprecision(15) << value;
  return text.str();
}

// The text goes to the log and, with the others of the message, to the reply.
void note(const Definition& definition, const std::string& text, std::vector<std::string>& notes) {
  notes.push_back(std::string(definition.rule.name) + ": " + text);
  log_warning(notes.back());
}

std::string joined(const std::vector<std::string>& notes) {
  std::string text;
  for (const std::string& each : notes) {
    text += text.empty() ? each : "; " + each;
  }
  return text;
}

// The Json of a value as the spec and the file show it.
Json json_of(const Definition& definition, double value) {
  switch (definition.rule.type) {
    case VariableType::kBool:
      return value != 0.0;
    case VariableType::kInt:
      return static_cast<std::int64_t>(value);
    case VariableType::kFloat:
    case VariableType::kString:  // refused by read_definitions()
      return value;
  }
  return value;
}

std::optional<double> read_switch(const Definition& definition, const Json& json, std::vector<std::string>& notes) {
  if (!json.is_boolean()) {
    note(definition, "expected true or false, refused", notes);
    return std::nullopt;
  }
  return json.get<bool>() ? 1.0 : 0.0;
}

double clamp_to_range(const Definition& definition, double value, std::vector<std::string>& notes) {
  const double clamped = std::clamp(value, definition.rule.min, definition.rule.max);
  if (clamped != value) {
    note(definition, format_number(value) + " limited to " + format_number(clamped), notes);
  }
  return clamped;
}

// A bool is never a number. A whole-number variable takes a float that is a whole number.
std::optional<double> read_number(const Definition& definition, const Json& json, std::vector<std::string>& notes) {
  if (!json.is_number()) {
    note(definition, "expected a number, refused", notes);
    return std::nullopt;
  }
  const double value = json.get<double>();
  if (!std::isfinite(value)) {
    note(definition, "NaN and infinity are refused", notes);
    return std::nullopt;
  }
  if (definition.rule.type == VariableType::kInt && value != std::trunc(value)) {
    note(definition, "expected a whole number, refused", notes);
    return std::nullopt;
  }
  return clamp_to_range(definition, value, notes);
}

std::optional<double> read_value(const Definition& definition, const Json& json, std::vector<std::string>& notes) {
  if (definition.rule.type == VariableType::kBool) {
    return read_switch(definition, json, notes);
  }
  return read_number(definition, json, notes);
}

msg::VariableSpecEntry spec_entry(const Definition& definition, double value) {
  msg::VariableSpecEntry entry;
  entry.name = std::string(definition.rule.name);
  entry.value = json_of(definition, value);
  entry.default_value = json_of(definition, default_of(definition.rule));
  if (definition.rule.has_range()) {
    entry.min = definition.rule.min;
    entry.max = definition.rule.max;
    entry.step = definition.rule.step;
  }
  entry.is_live = definition.rule.is_live;
  entry.description = std::string(definition.rule.description);
  return entry;
}

}  // namespace

Variables::Variables() {
  for (std::size_t i = 0; i < kVariableCount; ++i) {
    values_[i] = default_of(definitions()[i].rule);
  }
}

VariablesUpdate Variables::update(std::string_view key, const Json& changes) {
  VariablesUpdate update;
  std::vector<std::string> notes;
  bool is_variable_found = false;
  for (std::size_t i = 0; i < kVariableCount; ++i) {
    const Definition& definition = definitions()[i];
    const std::string name(definition.rule.name);
    if (definition.key != key || !changes.contains(name)) {
      continue;
    }
    is_variable_found = true;
    const std::optional<double> value = read_value(definition, changes.at(name), notes);
    if (!value) {
      continue;
    }
    update.is_accepted = true;
    if (*value != values_[i]) {
      values_[i] = *value;
      update.is_changed = true;
    }
  }
  if (!is_variable_found) {
    notes.push_back("no variable of the key " + std::string(key) + " in the message");  // not logged: it is no fault
  }
  update.text = joined(notes);
  return update;
}

msg::VariablesSpec Variables::spec(std::string_view key) const {
  msg::VariablesSpec spec;
  for (std::size_t i = 0; i < kVariableCount; ++i) {
    if (definitions()[i].key == key) {
      spec.variables.push_back(spec_entry(definitions()[i], values_[i]));
    }
  }
  return spec;
}

serial::Settings Variables::settings() const {
  serial::Settings packet{};
  packet.max_tilt_deg = static_cast<float>(values_[kMaxTiltDeg]);
  packet.max_tilt_speed_deg_s = static_cast<float>(values_[kMaxTiltSpeedDegS]);
  packet.glove_gain = static_cast<float>(values_[kGloveGain]);
  packet.glove_deadzone_deg = static_cast<float>(values_[kGloveDeadzoneDeg]);
  packet.is_vibration_enabled = static_cast<std::uint8_t>(values_[kIsVibrationEnabled] != 0.0 ? 1 : 0);
  packet.vibration_intensity_pct = static_cast<std::uint8_t>(values_[kVibrationIntensityPct]);
  packet.filter_strength = static_cast<float>(values_[kFilterStrength]);
  return packet;
}

Json Variables::to_json() const {
  Json json = {{std::string(kPlatformKey), Json::object()}, {std::string(kGloveKey), Json::object()}};
  for (std::size_t i = 0; i < kVariableCount; ++i) {
    const Definition& definition = definitions()[i];
    json[std::string(definition.key)][std::string(definition.rule.name)] = json_of(definition, values_[i]);
  }
  return json;
}

}  // namespace ondos::bridge
