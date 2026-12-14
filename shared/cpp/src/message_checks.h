// Building blocks of the generated message checks (shared/cpp/src/generated/messages.cpp, #258).
// Internal to shared/cpp: modules use parse_message, message_fields and check_message from ondos/generated/messages.h.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::detail {

// What a range violation does (IF-07 Checks rule): receivers of cs/command and cs/variables clamp and warn; every
// other topic rejects, the same as the Python and TypeScript schema checks.
enum class RangePolicy { Clamp, Reject };

// Where a value sits in a message, e.g. walls[2][3]. Built on the stack; turned into text only for a log entry.
class Path {
 public:
  static Path root() { return Path(nullptr, {}, 0, false); }
  [[nodiscard]] Path field(std::string_view name) const { return Path(this, name, 0, false); }
  [[nodiscard]] Path index(std::size_t i) const { return Path(this, {}, i, true); }
  [[nodiscard]] std::string str() const;

 private:
  Path(const Path* parent, std::string_view name, std::size_t index, bool is_index)
      : parent_(parent), name_(name), index_(index), is_index_(is_index) {}

  const Path* parent_;
  std::string_view name_;
  std::size_t index_;
  bool is_index_;
};

struct Checker {
  CheckLog& log;
  RangePolicy policy;

  // The first rejection is kept; later ones add nothing.
  void reject(const Path& path, const std::string& why) const;
  void warn(const Path& path, const std::string& what) const;
};

inline constexpr std::size_t kNoMaxItems = std::numeric_limits<std::size_t>::max();

bool expect_object(const Checker& c, const Json& value, const Path& path);
bool expect_array(const Checker& c, const Json& value, const Path& path, std::size_t min_items,
                  std::size_t max_items);

// Rejects every member of an object that is not in known (unevaluatedProperties / additionalProperties: false).
template <std::size_t N>
void reject_unknown_fields(const Checker& c, const Json& object, const Path& path,
                           const std::array<std::string_view, N>& known) {
  for (const auto& item : object.items()) {
    bool is_known = false;
    for (const auto name : known) {
      is_known = is_known || name == item.key();
    }
    if (!is_known) {
      c.reject(path, "unknown field '" + item.key() + "'");
    }
  }
}

// nullptr and a rejection when the field is missing.
const Json* required_field(const Checker& c, const Json& object, const Path& path, std::string_view name);
// nullptr when the field is missing.
const Json* optional_field(const Json& object, std::string_view name);

bool read_value(const Checker& c, const Json& value, const Path& path, double& out);
bool read_value(const Checker& c, const Json& value, const Path& path, bool& out);
bool read_value(const Checker& c, const Json& value, const Path& path, std::string& out);
// A number, boolean or string (variable values).
bool read_scalar(const Checker& c, const Json& value, const Path& path, Json& out);
// JSON Schema "integer": a number without a fraction (3 and 3.0); rejected when it does not fit Int.
bool read_integer(const Checker& c, const Json& value, const Path& path, std::int64_t& out);

template <typename Int, typename = std::enable_if_t<std::is_integral_v<Int> && !std::is_same_v<Int, bool>>>
bool read_value(const Checker& c, const Json& value, const Path& path, Int& out) {
  std::int64_t wide = 0;
  if (!read_integer(c, value, path, wide)) {
    return false;
  }
  bool fits = false;
  if constexpr (std::is_signed_v<Int>) {
    fits = wide >= static_cast<std::int64_t>(std::numeric_limits<Int>::min()) &&
           wide <= static_cast<std::int64_t>(std::numeric_limits<Int>::max());
  } else {
    fits = wide >= 0 && static_cast<std::uint64_t>(wide) <= std::numeric_limits<Int>::max();
  }
  if (!fits) {
    c.reject(path, "integer " + std::to_string(wide) + " is out of bounds");
    return false;
  }
  out = static_cast<Int>(wide);
  return true;
}

// Enums: a string that from_string (generated, found by argument-dependent lookup) knows.
template <typename Enum, typename = std::enable_if_t<std::is_enum_v<Enum>>, typename = void>
bool read_value(const Checker& c, const Json& value, const Path& path, Enum& out) {
  if (!value.is_string()) {
    c.reject(path, "expected a string, got " + std::string(value.type_name()));
    return false;
  }
  if (!from_string(value.get_ref<const std::string&>(), out)) {
    c.reject(path, "'" + value.get<std::string>() + "' is not an allowed value");
    return false;
  }
  return true;
}

struct Range {
  std::optional<double> minimum;
  std::optional<double> maximum;
  bool is_minimum_exclusive = false;
};

std::string number_text(double value);

// Clamps (and warns) or rejects, by the checker's policy. An exclusive minimum cannot be clamped to and is rejected.
template <typename Number>
void check_range(const Checker& c, const Path& path, Number& value, const Range& range) {
  const auto v = static_cast<double>(value);
  if (range.minimum && (range.is_minimum_exclusive ? v <= *range.minimum : v < *range.minimum)) {
    if (c.policy == RangePolicy::Reject || range.is_minimum_exclusive) {
      c.reject(path, number_text(v) + " is below the allowed range");
      return;
    }
    value = static_cast<Number>(*range.minimum);
    c.warn(path, number_text(v) + " clamped to " + number_text(*range.minimum));
  } else if (range.maximum && v > *range.maximum) {
    if (c.policy == RangePolicy::Reject) {
      c.reject(path, number_text(v) + " is above the allowed range");
      return;
    }
    value = static_cast<Number>(*range.maximum);
    c.warn(path, number_text(v) + " clamped to " + number_text(*range.maximum));
  }
}

// A number that must be one of a fixed set (e.g. replay speed); never clamped.
template <std::size_t N>
void check_in_set(const Checker& c, const Path& path, double value, const std::array<double, N>& allowed) {
  for (const auto a : allowed) {
    if (a == value) {
      return;
    }
  }
  c.reject(path, number_text(value) + " is not an allowed value");
}

void check_pattern(const Checker& c, const Path& path, const std::string& value, const std::regex& pattern);

// ---- writing (message_fields)
inline Json to_json_value(double value) { return value; }
inline Json to_json_value(bool value) { return value; }
inline Json to_json_value(int value) { return value; }
inline Json to_json_value(std::int64_t value) { return value; }
inline Json to_json_value(const std::string& value) { return value; }
inline Json to_json_value(const Json& value) { return value; }
inline Json to_json_value(const Cell& value) { return Json{{"row", value.row}, {"col", value.col}}; }
inline Json to_json_value(const BoardPoint& value) { return Json::array({value.x_mm, value.y_mm}); }

// Declared first so each template finds the others (e.g. std::optional<std::vector<Json>>).
template <typename Enum, typename = std::enable_if_t<std::is_enum_v<Enum>>>
Json to_json_value(Enum value);
template <typename T>
Json to_json_value(const std::optional<T>& value);
template <typename T>
Json to_json_value(const std::vector<T>& values);

template <typename Enum, typename>
Json to_json_value(Enum value) {
  return std::string(to_string(value));
}

template <typename T>
Json to_json_value(const std::optional<T>& value) {
  return value ? to_json_value(*value) : Json(nullptr);
}

template <typename T>
Json to_json_value(const std::vector<T>& values) {
  Json out = Json::array();
  for (const auto& v : values) {
    out.push_back(to_json_value(v));
  }
  return out;
}

inline Json to_json_value(const std::map<std::string, Json>& values) {
  Json out = Json::object();
  for (const auto& [name, value] : values) {
    out[name] = value;
  }
  return out;
}

}  // namespace ondos::detail
