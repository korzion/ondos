// Comparison test of C-T4 and C-T6 (#304, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py <TEST-ID> --input <case>` ran on each input folder of golden/c_t4/cases/ and
// golden/c_t6_run_test/cases/, and its output was saved in golden/c_t4/python_c_t4_golden.json and
// golden/c_t6_run_test/python_c_t6_golden.json (see the README next to them; golden/c_t6/ holds the data of the
// C-T6 game simulation, #307). The clips of the cases have no camera noise, so both sides play the same frames; C++
// plays them on the fakes' virtual clock. The C++ tests run on the same folders and must print the same lines and end
// with the same exit code.
#include <gtest/gtest.h>

#include <string>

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

// The Python Vision has no target selection, so the selected target of the fixture has no golden output.
TEST(CT4SelectedTarget, TheFixturePassesOnTheMarkerAndOnTheSelectedTarget) {
  const std::string fixture_dir = std::string(ONDOS_MODULE_DIR) + "/fixtures/C-T4";
  const RunResult run = run_test("C-T4", "Exit detection", "C-R4", c_t4, fixture_dir);
  EXPECT_EQ(run.exit_code, kExitPass) << run.out;
  EXPECT_NE(run.out.find("PASS  ball 5 mm outside the selected target"), std::string::npos) << run.out;
  EXPECT_NE(run.out.find("PASS  ball on the exit marker with a selected target"), std::string::npos) << run.out;
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
