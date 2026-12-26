// Comparison test of C-T3 (#302, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py C-T3 --input <case>` ran on each input folder of golden/c_t3/cases/, and its output was
// saved in golden/c_t3/python_c_t3_golden.json (golden/c_t3/README.md). The cases make synthetic clips without camera
// noise, so both sides scan the same frames. The C++ test runs on the same folders on the fakes' virtual clock and must
// print the same lines and end with the same exit code.
#include <gtest/gtest.h>

#include <regex>
#include <string>

#include "c_tests.h"
#include "run_comparison.h"

namespace ondos::vision::requirement_tests {
namespace {

// A scan id holds the local time of the scan (IF-04 "scan-<time>"), which differs from run to run.
std::string with_scan_time_placeholder(const std::string& text) {
  static const std::regex scan_id(R"(scan-\d{8}-\d{6}(-\d+)?)");
  return std::regex_replace(text, scan_id, "scan-<TIME>");
}

TEST(CT3Comparison, SameOutputAsPython) {
  expect_same_output("c_t3", "c_t3", "C-T3", "Maze scan", "C-R3", c_t3, with_scan_time_placeholder);
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
