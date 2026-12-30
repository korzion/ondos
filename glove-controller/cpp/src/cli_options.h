// Internal CLI option parsing helpers shared by bench_session.cpp and capture_serial.cpp (#296).
#pragma once

#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "text_parsing.h"

namespace ondos::glove_controller::detail {

inline bool matches_option(std::string_view arg, std::string_view name) {
  if (arg == name) {
    return true;
  }
  return arg.size() > name.size() && arg.substr(0, name.size()) == name && arg[name.size()] == '=';
}

inline std::string require_option_value(const std::vector<std::string>& args, std::size_t& index,
                                        std::string_view name) {
  const std::string& arg = args[index];
  const std::string prefix = std::string(name) + "=";
  if (arg.rfind(prefix, 0) == 0) {
    return arg.substr(prefix.size());
  }
  if (index + 1 >= args.size()) {
    throw std::invalid_argument("missing value for " + std::string(name));
  }
  ++index;
  return args[index];
}

inline unsigned parse_positive_baud(std::string_view text) {
  const auto parsed = parse_int64(text);
  if (!parsed || *parsed <= 0 || *parsed > 10000000) {
    throw std::invalid_argument("invalid --baud value: " + std::string(text));
  }
  return static_cast<unsigned>(*parsed);
}

}  // namespace ondos::glove_controller::detail
