// What the checks of the A tests return, for TestContext::check().
#pragma once

#include <iomanip>
#include <sstream>
#include <string>

namespace ondos::tilting_platform::requirement_tests {

struct CheckResult {
  std::string name;
  bool ok = false;
  std::string detail;
};

// The number with this many decimals, for a detail text.
inline std::string fixed(double value, int decimals) {
  std::ostringstream text;
  text << std::fixed << std::setprecision(decimals) << value;
  return text.str();
}

}  // namespace ondos::tilting_platform::requirement_tests
