// How a test ends early. Thrown inside TestContext and caught by TestSuite::run (test_suite.cpp); the bus part
// (test_suite_bus.cpp) throws them too.
#pragma once

#include <stdexcept>
#include <string>

namespace ondos::test_suite_detail {

// TestContext::not_implemented(): "<TEST-ID>: NOT IMPLEMENTED", exit code 2.
struct NotImplemented {};

// TestContext::needs_hardware(reason): skipped explicitly, exit code 3.
struct NeedsHardware {
  std::string reason;
};

// An input file is missing (FileNotFoundError in shared/testing): one FAIL line with the text, exit code 1.
class MissingInput : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

// No broker answers (SystemExit in shared/testing): the text goes to stderr, exit code 1.
class BrokerMissing : public std::runtime_error {
 public:
  using std::runtime_error::runtime_error;
};

}  // namespace ondos::test_suite_detail
