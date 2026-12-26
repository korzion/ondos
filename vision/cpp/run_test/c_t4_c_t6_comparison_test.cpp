// Comparison test of C-T4 and C-T6 (#304, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py <TEST-ID> --input <case>` ran on each input folder of golden/c_t4/cases/ and
// golden/c_t6_run_test/cases/, and its output was saved in golden/c_t4/python_c_t4_golden.json and
// golden/c_t6_run_test/python_c_t6_golden.json (see the README next to them; golden/c_t6/ holds the data of the
// C-T6 game simulation, #307). The cases have no clips, which only
// vision/run_test.py plays for now. The C++ tests run on the same folders and must print the same lines and end with
// the same exit code.
#include <gtest/gtest.h>

#include "c_tests.h"
#include "run_comparison.h"

namespace ondos::vision::requirement_tests {
namespace {

TEST(CT4Comparison, SameOutputAsPython) {
  expect_same_output("c_t4", "c_t4", "C-T4", "Exit detection", "C-R4", c_t4);
}

TEST(CT6Comparison, SameOutputAsPython) {
  expect_same_output("c_t6_run_test", "c_t6", "C-T6", "Wall hits", "C-R6", c_t6);
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
