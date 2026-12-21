#include "app/variable_row.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>

namespace ondos::control_station {
namespace {

constexpr double kDecimalBase = 10.0;
// More decimals than any step of variables.json has; a step finer than this is shown with this many.
constexpr int kMaxDecimals = 6;
// How close step * 10^n must be to a whole number to count as one: far above the error of a double, far below 10^-6.
constexpr double kWholeNumberTolerance = 1e-9;
// Larger whole numbers JavaScript writes with an exponent; none of our variables is near it.
constexpr double kLargestPlainWholeNumber = 1e15;

bool is_whole_number(double value, double tolerance) { return std::abs(value - std::round(value)) < tolerance; }

}  // namespace

VariableControl control_of(const msg::VariableSpecEntry& spec) {
  if (spec.choices) {
    return VariableControl::kChoice;
  }
  if (spec.value.is_boolean()) {
    return VariableControl::kSwitch;
  }
  if (spec.value.is_number()) {
    return spec.min && spec.max ? VariableControl::kSlider : VariableControl::kNumber;
  }
  return VariableControl::kText;
}

std::optional<std::string> find_spec_problem(const msg::VariableSpecEntry& spec) {
  if (spec.choices && spec.choices->empty()) {
    return "the choice list is empty";
  }
  if (spec.choices && std::find(spec.choices->begin(), spec.choices->end(), spec.value) == spec.choices->end()) {
    return "value " + spec.value.dump() + " is not one of the choices";
  }
  return std::nullopt;
}

bool is_same_layout(const msg::VariableSpecEntry& a, const msg::VariableSpecEntry& b) {
  return control_of(a) == control_of(b) && a.min == b.min && a.max == b.max && a.step == b.step &&
         a.choices == b.choices && a.is_live == b.is_live && a.description == b.description;
}

double step_of(const msg::VariableSpecEntry& spec) { return spec.step.value_or(kDefaultStep); }

int decimals_of(double step) {
  double scaled = step;
  for (int decimals = 0; decimals < kMaxDecimals; ++decimals) {
    if (is_whole_number(scaled, kWholeNumberTolerance * std::pow(kDecimalBase, decimals))) {
      return decimals;
    }
    scaled *= kDecimalBase;
  }
  return kMaxDecimals;
}

double snap_to_step(double value, double min, double max, double step) {
  double snapped = value;
  if (step > 0.0) {
    // The last step at or below max: max itself is no value of the slider when it is not on a step.
    const double last_step = std::floor((max - min) / step + kWholeNumberTolerance);
    snapped = min + std::min(std::round((value - min) / step), last_step) * step;
    // min + n * step is not exact in binary (0.1 * 3 = 0.30000000000000004): keep the decimals of the step only.
    const double scale = std::pow(kDecimalBase, decimals_of(step));
    snapped = std::round(snapped * scale) / scale;
  }
  return std::clamp(snapped, min, max);
}

Json number_value(double value, int decimals) {
  if (decimals == 0 && std::abs(value) < kLargestPlainWholeNumber) {
    return static_cast<std::int64_t>(std::llround(value));
  }
  return value;
}

std::string choice_text(const Json& choice) {
  if (choice.is_string()) {
    return choice.get<std::string>();
  }
  if (choice.is_number_float()) {
    const double value = choice.get<double>();
    if (is_whole_number(value, std::numeric_limits<double>::epsilon()) && std::abs(value) < kLargestPlainWholeNumber) {
      return std::to_string(static_cast<std::int64_t>(value));  // JavaScript writes 2.0 as 2
    }
  }
  return choice.dump();  // shortest text that reads back as the same number, as JavaScript writes it
}

BuiltVariable built_variable(std::string_view key, const msg::VariableSpecEntry& spec) {
  BuiltVariable built;
  built.key = key;
  built.name = spec.name;
  built.control = control_of(spec);
  if (built.control == VariableControl::kSlider || built.control == VariableControl::kNumber) {
    built.min = spec.min;
    built.max = spec.max;
    built.step = step_of(spec);
  }
  if (built.control == VariableControl::kChoice) {
    std::vector<std::string> texts;
    for (const Json& choice : *spec.choices) {
      texts.push_back(choice_text(choice));
    }
    built.choices = std::move(texts);
  }
  built.is_live = spec.is_live;
  built.description = spec.description;
  return built;
}

Json logged_value(const msg::VariableSpecEntry& spec, const Json& value) {
  return control_of(spec) == VariableControl::kChoice ? Json(choice_text(value)) : value;
}

}  // namespace ondos::control_station
