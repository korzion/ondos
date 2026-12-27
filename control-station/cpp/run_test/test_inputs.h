// Small helpers for the values a test reads from its fixture folder.
#pragma once

#include <chrono>
#include <cstdint>
#include <exception>
#include <optional>
#include <sstream>
#include <string>

#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

constexpr double kMsPerS = 1000.0;

inline std::chrono::milliseconds to_ms(double seconds) {
  return std::chrono::milliseconds(static_cast<std::int64_t>(seconds * kMsPerS));
}

// A limit of params.json as a person writes it: 100, not 100.0.
inline std::string short_text(double value) {
  std::ostringstream text;
  text << value;
  return text.str();
}

// What load() returns. If it throws because an edited file cannot be used: no value, after a FAIL line with the reason.
template <typename Load>
auto load_or_fail(TestContext& t, const std::string& check_name, Load load) -> std::optional<decltype(load())> {
  try {
    return load();
  } catch (const std::exception& error) {
    t.check(check_name, false, error.what());
    return std::nullopt;
  }
}

}  // namespace ondos::control_station::requirement_tests
