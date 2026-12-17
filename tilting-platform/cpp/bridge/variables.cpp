#include "variables.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <string>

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

void warn(const Definition& definition, const std::string& text) {
  log_warning(std::string(definition.key) + "/" + std::string(definition.name) + ": " + text);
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

std::optional<double> read_switch(const Definition& definition, const Json& json) {
  if (!json.is_boolean()) {
    warn(definition, "expected true or false, dropped");
    return std::nullopt;
  }
  return json.get<bool>() ? 1.0 : 0.0;
}

double clamp_to_range(const Definition& definition, double value) {
  const double clamped = std::clamp(value, definition.min, definition.max);
  if (clamped != value) {
    warn(definition, "value " + std::to_string(value) + " is out of range, clamped to " + std::to_string(clamped));
  }
  return clamped;
}

// A bool is never a number. A whole-number variable takes a float that is a whole number.
std::optional<double> read_number(const Definition& definition, const Json& json) {
  if (!json.is_number()) {
    warn(definition, "expected a number, dropped");
    return std::nullopt;
  }
  const double value = json.get<double>();
  if (!std::isfinite(value)) {
    warn(definition, "NaN and infinity are dropped");
    return std::nullopt;
  }
  if (definition.kind == Kind::kWholeNumber && value != std::trunc(value)) {
    warn(definition, "expected a whole number, dropped");
    return std::nullopt;
  }
  return clamp_to_range(definition, value);
}

std::optional<double> read_value(const Definition& definition, const Json& json) {
  if (definition.kind == Kind::kSwitch) {
    return read_switch(definition, json);
  }
  return read_number(definition, json);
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

bool Variables::update(std::string_view key, const Json& changes) {
  bool is_changed = false;
  for (std::size_t i = 0; i < kDefinitions.size(); ++i) {
    const Definition& definition = kDefinitions[i];
    if (definition.key != key || !changes.contains(std::string(definition.name))) {
      continue;
    }
    const std::optional<double> value = read_value(definition, changes.at(std::string(definition.name)));
    if (value && *value != values_[i]) {
      values_[i] = *value;
      is_changed = true;
    }
  }
  return is_changed;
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
