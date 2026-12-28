// Names in one text, for the PASS/FAIL lines.
#pragma once

#include <string>

namespace ondos::control_station::requirement_tests {

template <typename Names>
std::string joined(const Names& names, const std::string& separator = ", ") {
  std::string text;
  for (const auto& name : names) {
    text += (text.empty() ? "" : separator) + std::string(name);
  }
  return text;
}

}  // namespace ondos::control_station::requirement_tests
