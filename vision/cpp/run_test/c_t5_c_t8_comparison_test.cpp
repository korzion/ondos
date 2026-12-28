// Comparison test of C-T5 and C-T8 (#309, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py <TEST-ID> --input <case>` ran on each input folder of golden/c_t5/cases/ and
// golden/c_t8/cases/, and its output was saved next to them (the READMEs there). The synthetic clips of the cases have
// no camera noise, so both sides play the same frames. The C++ tests run on the same folders on the fakes' virtual
// clock, C-T8 with EditMonitor in the loop (threads do not follow that clock), and must print the same lines and end
// with the same exit code.
#include <gtest/gtest.h>

#include <regex>
#include <string>

#include "c_tests.h"
#include "run_comparison.h"

namespace ondos::vision::requirement_tests {
namespace {

// Python played the clips in real time: the ids of new scans (they hold the local time), the measured times and the
// number of routes differ from run to run.
std::string without_run_times(const std::string& text) {
  static const std::regex scan_id(R"(scan-\d{8}-\d{6}(-\d+)?)");
  static const std::regex hand_delay(R"(\(after \d+\.\d\d s\))");
  static const std::regex no_route_time(R"(none in \d+\.\d s)");
  static const std::regex route_count(R"(\(\d+ routes, )");
  std::string same = std::regex_replace(text, scan_id, "scan-<TIME>");
  same = std::regex_replace(same, hand_delay, "(after <TIME>)");
  same = std::regex_replace(same, no_route_time, "none in <TIME>");
  return std::regex_replace(same, route_count, "(<N> routes, ");
}

TEST(CT5Comparison, SameOutputAsPython) {
  expect_same_output("c_t5", "c_t5", "C-T5", "Lost ball", "C-R5", c_t5);
}

TEST(CT8Comparison, SameOutputAsPython) {
  const auto c_t8_in_the_loop = [](TestContext& t) { c_t8_with(t, false); };
  expect_same_output("c_t8", "c_t8", "C-T8", "Maze change", "C-R8", c_t8_in_the_loop, without_run_times);
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
