// The checks of a rule that the unit tests can try without a bus or a window; the test prints them.
#pragma once

#include <string>
#include <vector>

#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

// One PASS/FAIL line of the test's output.
struct CheckResult {
  std::string name;
  bool is_ok = false;
  std::string detail;
};

// Prints every result as "<label>: <name>".
inline void print_results(TestContext& t, const std::string& label, const std::vector<CheckResult>& results) {
  for (const CheckResult& result : results) {
    t.check(label + ": " + result.name, result.is_ok, result.detail);
  }
}

}  // namespace ondos::control_station::requirement_tests
