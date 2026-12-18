#include "variables.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iomanip>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

#include "log.h"

namespace ondos::bridge {
namespace {

enum class Kind { kNumber, kWholeNumber, kSwitch };

struct Definition {
  std::string_view key;
  std::string_view name;
  Kind kind;
  double min;  // not used by a switch
  double max;
  double step;
  double default_value;
  std::string_view description;
};

// Defaults and limits match the firmware (PlatformSettings in PlatformController.h); the descriptions are from the
// design document, A.7 and B.7. The position of a variable is its index in Variables::values_.
enum Index : std::size_t {
  kMaxTiltDeg,
  kMaxTiltSpeedDegS,
  kGloveGain,
  kGloveDeadzoneDeg,
  kIsVibrationEnabled,
  kVibrationIntensityPct,
  kFilterStrength,
};

static_assert(kFilterStrength + 1 == kVariableCount, "one definition per variable");

constexpr std::array<Definition, kVariableCount> kDefinitions = {{
    {kPlatformKey, "max_tilt_deg", Kind::kNumber, 0.0, 15.0, 0.5, 12.0, "Maximum allowed platform tilt angle."},
    {kPlatformKey, "max_tilt_speed_deg_s", Kind::kNumber, 20.0, 120.0, 5.0, 60.0, "Maximum platform tilt speed."},
    {kPlatformKey, "glove_gain", Kind::kNumber, 0.0, 3.0, 0.1, 1.0,
     "Controls the sensitivity of platform response to glove movements."},
    {kPlatformKey, "glove_deadzone_deg", Kind::kNumber, 0.0, 10.0, 0.1, 1.5,
     "Minimum glove angle required to generate platform movement."},
    {kGloveKey, "is_vibration_enabled", Kind::kSwitch, 0.0, 0.0, 0.0, 1.0, "Toggles haptic feedback on/off."},
    {kGloveKey, "vibration_intensity_pct", Kind::kWholeNumber, 0.0, 100.0, 1.0, 100.0,
     "Master volume for vibration strength."},
    {kGloveKey, "filter_strength", Kind::kNumber, 0.0, 1.0, 0.05, 1.0, "Smoothing factor for IMU noise."},
}};

// 20 or 20.5, not 20.000000. A stream also prints a very large number, which a cast to an integer cannot.
std::string format_number(double value) {
  std::ostringstream text;
  text << std::setprecision(15) << value;
  return text.str();
}

// The text goes to the log and, with the others of the message, to the reply.
void note(const Definition& definition, const std::string& text, std::vector<std::string>& notes) {
  notes.push_back(std::string(definition.name) + ": " + text);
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
  switch (definition.kind) {
    case Kind::kSwitch:
      return value != 0.0;
    case Kind::kWholeNumber:
      return static_cast<std::int64_t>(value);
    case Kind::kNumber:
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
  const double clamped = std::clamp(value, definition.min, definition.max);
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
  if (definition.kind == Kind::kWholeNumber && value != std::trunc(value)) {
    note(definition, "expected a whole number, refused", notes);
    return std::nullopt;
  }
  return clamp_to_range(definition, value, notes);
}

std::optional<double> read_value(const Definition& definition, const Json& json, std::vector<std::string>& notes) {
  if (definition.kind == Kind::kSwitch) {
    return read_switch(definition, json, notes);
  }
  return read_number(definition, json, notes);
}

msg::VariableSpecEntry spec_entry(const Definition& definition, double value) {
  msg::VariableSpecEntry entry;
  entry.name = std::string(definition.name);
  entry.value = json_of(definition, value);
  entry.default_value = json_of(definition, definition.default_value);
  if (definition.kind != Kind::kSwitch) {
    entry.min = definition.min;
    entry.max = definition.max;
    entry.step = definition.step;
  }
  entry.is_live = true;
  entry.description = std::string(definition.description);
  return entry;
}

}  // namespace

Variables::Variables() {
  for (std::size_t i = 0; i < kDefinitions.size(); ++i) {
    values_[i] = kDefinitions[i].default_value;
  }
}

VariablesUpdate Variables::update(std::string_view key, const Json& changes) {
  VariablesUpdate update;
  std::vector<std::string> notes;
  bool is_variable_found = false;
  for (std::size_t i = 0; i < kDefinitions.size(); ++i) {
    const Definition& definition = kDefinitions[i];
    if (definition.key != key || !changes.contains(std::string(definition.name))) {
      continue;
    }
    is_variable_found = true;
    const std::optional<double> value = read_value(definition, changes.at(std::string(definition.name)), notes);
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
  for (std::size_t i = 0; i < kDefinitions.size(); ++i) {
    if (kDefinitions[i].key == key) {
      spec.variables.push_back(spec_entry(kDefinitions[i], values_[i]));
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
  for (std::size_t i = 0; i < kDefinitions.size(); ++i) {
    const Definition& definition = kDefinitions[i];
    json[std::string(definition.key)][std::string(definition.name)] = json_of(definition, values_[i]);
  }
  return json;
}

}  // namespace ondos::bridge
