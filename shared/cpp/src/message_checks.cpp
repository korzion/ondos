#include "message_checks.h"

#include <cmath>
#include <sstream>

namespace ondos::detail {

namespace {
constexpr std::string_view kRootText = "message";
}  // namespace

std::string Path::str() const {
  std::string text;
  if (parent_ != nullptr) {
    text = parent_->str();
    if (text == kRootText) {
      text.clear();
    }
  }
  if (is_index_) {
    text += "[" + std::to_string(index_) + "]";
  } else if (!name_.empty()) {
    text += (text.empty() ? "" : ".") + std::string(name_);
  }
  return text.empty() ? std::string(kRootText) : text;
}

void Checker::reject(const Path& path, const std::string& why) const {
  if (log.rejection.empty()) {
    log.rejection = path.str() + ": " + why;
  }
}

void Checker::warn(const Path& path, const std::string& what) const { log.warnings.push_back(path.str() + ": " + what); }

bool expect_object(const Checker& c, const Json& value, const Path& path) {
  if (!value.is_object()) {
    c.reject(path, "expected an object, got " + std::string(value.type_name()));
    return false;
  }
  return true;
}

bool expect_array(const Checker& c, const Json& value, const Path& path, std::size_t min_items,
                  std::size_t max_items) {
  if (!value.is_array()) {
    c.reject(path, "expected an array, got " + std::string(value.type_name()));
    return false;
  }
  if (value.size() < min_items || value.size() > max_items) {
    c.reject(path, std::to_string(value.size()) + " items, allowed " + std::to_string(min_items) + " to " +
                       std::to_string(max_items));
    return false;
  }
  return true;
}

const Json* required_field(const Checker& c, const Json& object, const Path& path, std::string_view name) {
  const Json* field = optional_field(object, name);
  if (field == nullptr) {
    c.reject(path, "missing field '" + std::string(name) + "'");
  }
  return field;
}

const Json* optional_field(const Json& object, std::string_view name) {
  const auto it = object.find(name);
  return it == object.end() ? nullptr : &*it;
}

bool read_value(const Checker& c, const Json& value, const Path& path, double& out) {
  if (!value.is_number()) {
    c.reject(path, "expected a number, got " + std::string(value.type_name()));
    return false;
  }
  out = value.get<double>();
  if (!std::isfinite(out)) {
    c.reject(path, "not a finite number");
    return false;
  }
  return true;
}

bool read_value(const Checker& c, const Json& value, const Path& path, bool& out) {
  if (!value.is_boolean()) {
    c.reject(path, "expected a boolean, got " + std::string(value.type_name()));
    return false;
  }
  out = value.get<bool>();
  return true;
}

bool read_value(const Checker& c, const Json& value, const Path& path, std::string& out) {
  if (!value.is_string()) {
    c.reject(path, "expected a string, got " + std::string(value.type_name()));
    return false;
  }
  out = value.get<std::string>();
  return true;
}

bool read_scalar(const Checker& c, const Json& value, const Path& path, Json& out) {
  if (!value.is_number() && !value.is_boolean() && !value.is_string()) {
    c.reject(path, "expected a number, boolean or string, got " + std::string(value.type_name()));
    return false;
  }
  out = value;
  return true;
}

bool read_integer(const Checker& c, const Json& value, const Path& path, std::int64_t& out) {
  if (value.is_number_integer()) {
    if (value.is_number_unsigned() &&
        value.get<std::uint64_t>() > static_cast<std::uint64_t>(std::numeric_limits<std::int64_t>::max())) {
      c.reject(path, "integer is too large");
      return false;
    }
    out = value.get<std::int64_t>();
    return true;
  }
  if (value.is_number_float()) {
    const double d = value.get<double>();
    // 2^63: the first double above every int64.
    if (std::isfinite(d) && std::trunc(d) == d && std::fabs(d) < 9223372036854775808.0) {
      out = static_cast<std::int64_t>(d);
      return true;
    }
  }
  c.reject(path, "expected an integer, got " + (value.is_number() ? number_text(value.get<double>())
                                                                     : std::string(value.type_name())));
  return false;
}

std::string number_text(double value) {
  std::ostringstream text;
  text << value;
  return text.str();
}

void check_pattern(const Checker& c, const Path& path, const std::string& value, const std::regex& pattern) {
  // gen_cpp.py accepts only ^...$ patterns. regex_match, because in MSVC ^ and $ also match at a line break.
  if (!std::regex_match(value, pattern)) {
    c.reject(path, "'" + value + "' has the wrong format");
  }
}

}  // namespace ondos::detail
