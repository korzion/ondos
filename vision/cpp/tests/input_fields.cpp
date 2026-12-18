#include "input_fields.h"

#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <system_error>

namespace ondos::vision::tests {
namespace {

// Python's repr() of a float writes the exponent form below 1e-4 and from 1e16 on (float_repr_style 'short').
constexpr int kReprSmallestFixedExponent = -4;
constexpr int kReprLargestFixedExponent = 16;
constexpr std::size_t kDoubleCharsMax = 32;
constexpr unsigned char kFirstPrintable = 0x20;
constexpr unsigned char kDelete = 0x7f;

// fields[name]; a missing name is the KeyError of Python, whose text is the repr of the name.
const Json& field(const Json& fields, const std::string& name) {
  if (!fields.is_object() || !fields.contains(name)) {
    throw InputError(python_repr(Json(name)));
  }
  return fields.at(name);
}

bool is_whole(const Json& value) { return value.is_number_integer(); }

// Python's '{:g}' of a number (6 significant digits).
std::string g_format(double value) {
  char text[kDoubleCharsMax];
  std::snprintf(text, sizeof(text), "%g", value);
  return text;
}

std::string float_repr(double value) {
  if (value == 0.0) {
    return std::signbit(value) ? "-0.0" : "0.0";
  }
  // The shortest digits that read back as the same double, then placed as Python places them.
  char text[kDoubleCharsMax];
  const auto result = std::to_chars(text, text + sizeof(text), value, std::chars_format::scientific);
  const std::string scientific(text, result.ptr);
  const auto e_at = scientific.find('e');
  const int exponent = std::atoi(scientific.c_str() + e_at + 1);
  std::string mantissa = scientific.substr(0, e_at);
  const bool is_negative = mantissa[0] == '-';
  if (is_negative) {
    mantissa.erase(0, 1);
  }
  std::string digits = mantissa.substr(0, 1) + (mantissa.size() > 2 ? mantissa.substr(2) : std::string());
  std::string out;
  if (exponent < kReprSmallestFixedExponent || exponent >= kReprLargestFixedExponent) {
    out = digits.substr(0, 1);
    if (digits.size() > 1) {
      out += "." + digits.substr(1);
    }
    char exponent_text[kDoubleCharsMax];
    std::snprintf(exponent_text, sizeof(exponent_text), "e%c%02d", exponent < 0 ? '-' : '+', std::abs(exponent));
    out += exponent_text;
  } else if (exponent < 0) {
    out = "0." + std::string(static_cast<std::size_t>(-exponent - 1), '0') + digits;
  } else {
    const auto whole_digits = static_cast<std::size_t>(exponent) + 1;
    if (digits.size() <= whole_digits) {
      out = digits + std::string(whole_digits - digits.size(), '0') + ".0";
    } else {
      out = digits.substr(0, whole_digits) + "." + digits.substr(whole_digits);
    }
  }
  return is_negative ? "-" + out : out;
}

std::string string_repr(const std::string& text) {
  const bool use_double_quotes = text.find('\'') != std::string::npos && text.find('"') == std::string::npos;
  const char quote = use_double_quotes ? '"' : '\'';
  std::string out(1, quote);
  for (const char c : text) {
    const auto byte = static_cast<unsigned char>(c);
    if (c == quote || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      out += "\\r";
    } else if (c == '\t') {
      out += "\\t";
    } else if (byte < kFirstPrintable || byte == kDelete) {
      char escaped[8];
      std::snprintf(escaped, sizeof(escaped), "\\x%02x", byte);
      out += escaped;
    } else {
      out += c;  // other characters, UTF-8 included, stay as they are
    }
  }
  return out + quote;
}

}  // namespace

bool is_number(const Json& value) { return value.is_number(); }

int whole_number(const Json& fields, const std::string& name, int minimum) {
  const Json& value = field(fields, name);
  const bool fits = value.is_number_unsigned()
                        ? value.get<std::uint64_t>() <= static_cast<std::uint64_t>(std::numeric_limits<int>::max())
                        : is_whole(value) && value.get<std::int64_t>() >= std::numeric_limits<int>::min() &&
                              value.get<std::int64_t>() <= std::numeric_limits<int>::max();
  if (!fits || value.get<std::int64_t>() < minimum) {
    throw InputError(name + " must be a whole number of at least " + std::to_string(minimum) + ", got " +
                     python_repr(value));
  }
  return value.get<int>();
}

double number(const Json& fields, const std::string& name, std::optional<double> minimum) {
  const Json& value = field(fields, name);
  if (!is_number(value) || (minimum && value.get<double>() < *minimum)) {
    const std::string limit = minimum ? " of at least " + g_format(*minimum) : std::string();
    throw InputError(name + " must be a number" + limit + ", got " + python_repr(value));
  }
  return value.get<double>();
}

std::vector<double> numbers(const Json& fields, const std::string& name, std::size_t count) {
  const Json& value = field(fields, name);
  bool ok = value.is_array() && value.size() == count;
  for (std::size_t i = 0; ok && i < value.size(); ++i) {
    ok = is_number(value[i]);
  }
  if (!ok) {
    throw InputError(name + " must be a list of " + std::to_string(count) + " numbers, got " + python_repr(value));
  }
  return value.get<std::vector<double>>();
}

std::vector<double> number_range(const Json& fields, const std::string& name) {
  auto range = numbers(fields, name, 2);
  if (range[0] > range[1]) {
    throw InputError(name + " must be [lowest, highest], got " + python_repr(fields.at(name)));
  }
  return range;
}

std::vector<int> whole_numbers(const Json& fields, const std::string& name, std::size_t count, int lowest,
                               std::optional<int> highest) {
  const Json& value = field(fields, name);
  bool ok = value.is_array() && value.size() == count;
  for (std::size_t i = 0; ok && i < value.size(); ++i) {
    const Json& item = value[i];
    ok = is_whole(item) && item.get<std::int64_t>() >= lowest && (!highest || item.get<std::int64_t>() <= *highest);
  }
  if (!ok) {
    const std::string limits = highest ? "from " + std::to_string(lowest) + " to " + std::to_string(*highest)
                                       : "from " + std::to_string(lowest);
    throw InputError(name + " must be " + std::to_string(count) + " whole numbers " + limits + ", got " +
                     python_repr(value));
  }
  return value.get<std::vector<int>>();
}

std::string python_repr(const Json& value) {
  switch (value.type()) {
    case Json::value_t::null:
      return "None";
    case Json::value_t::boolean:
      return value.get<bool>() ? "True" : "False";
    case Json::value_t::number_integer:
      return std::to_string(value.get<std::int64_t>());
    case Json::value_t::number_unsigned:
      return std::to_string(value.get<std::uint64_t>());
    case Json::value_t::number_float:
      return float_repr(value.get<double>());
    case Json::value_t::string:
      return string_repr(value.get<std::string>());
    case Json::value_t::array: {
      std::string out = "[";
      for (std::size_t i = 0; i < value.size(); ++i) {
        out += (i == 0 ? "" : ", ") + python_repr(value[i]);
      }
      return out + "]";
    }
    case Json::value_t::object: {
      std::string out = "{";
      bool first = true;
      for (const auto& item : value.items()) {
        out += (first ? "" : ", ") + string_repr(item.key()) + ": " + python_repr(item.value());
        first = false;
      }
      return out + "}";
    }
    default:
      return value.dump();  // binary and discarded values do not come from json.load
  }
}

}  // namespace ondos::vision::tests
