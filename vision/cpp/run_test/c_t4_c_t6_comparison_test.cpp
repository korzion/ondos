// Comparison test of C-T4 and C-T6 (#304, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py <TEST-ID> --input <case>` ran on each input folder of golden/c_t4/cases/ and
// golden/c_t6_run_test/cases/, and its output was saved in golden/c_t4/python_c_t4_golden.json and
// golden/c_t6_run_test/python_c_t6_golden.json (see the README next to them; golden/c_t6/ holds the data of the
// C-T6 game simulation, #307). The cases have no clips, which only
// vision/run_test.py plays for now. The C++ tests run on the same folders and must print the same lines and end with
// the same exit code.
#include <gtest/gtest.h>

#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "c_tests.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {
namespace {

// The golden output of one test: <folder>/python_<file_test>_golden.json.
const Json& golden(const std::string& folder, const std::string& file_test) {
  static std::map<std::string, Json> data;
  auto found = data.find(folder);
  if (found == data.end()) {
    std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/" + folder + "/python_" + file_test + "_golden.json");
    found = data.emplace(folder, Json::parse(input)).first;
  }
  return found->second;
}

struct RunResult {
  int exit_code = -1;
  std::string out;
};

RunResult run_test(const std::string& test_id, const std::string& title, const std::string& requirement,
                   const TestSuite::TestFunction& test, const std::string& input_dir) {
  TestSuite suite(ONDOS_MODULE_DIR);
  suite.add(test_id, title, requirement, test);
  std::vector<std::string> storage{"run_test", test_id, "--input", input_dir};
  std::vector<char*> argv;
  for (auto& argument : storage) {
    argv.push_back(argument.data());
  }
  ::testing::internal::CaptureStdout();
  RunResult run;
  run.exit_code = suite.main(static_cast<int>(argv.size()), argv.data());
  std::cout.flush();
  run.out = ::testing::internal::GetCapturedStdout();
  return run;
}

// The first line names the input folder; the golden output has <INPUT> there. The folder is replaced as the runner
// prints it, which depends on the platform (Windows prints it with backslashes).
std::string with_input_placeholder(std::string text) {
  const std::string label = "inputs: ";
  const auto line_end = text.find('\n');
  const auto at = text.rfind(label, line_end);
  if (at != std::string::npos) {
    const auto start = at + label.size();
    text.replace(start, line_end - start, "<INPUT>");
  }
  return text;
}

void expect_same_output(const std::string& folder, const std::string& file_test, const std::string& test_id,
                        const std::string& title, const std::string& requirement,
                        const TestSuite::TestFunction& test) {
  const Json& cases = golden(folder, file_test).at("cases");
  ASSERT_FALSE(cases.empty());
  for (const auto& expected : cases) {
    const std::string name = expected.at("name");
    const std::string input_dir = std::string(ONDOS_VISION_GOLDEN_DIR) + "/" + folder + "/cases/" + name;
    const RunResult run = run_test(test_id, title, requirement, test, input_dir);
    EXPECT_EQ(with_input_placeholder(run.out), expected.at("stdout").get<std::string>()) << name;
    EXPECT_EQ(run.exit_code, expected.at("exit_code").get<int>()) << name;
  }
}

TEST(CT4Comparison, SameOutputAsPython) {
  expect_same_output("c_t4", "c_t4", "C-T4", "Exit detection", "C-R4", c_t4);
}

TEST(CT6Comparison, SameOutputAsPython) {
  expect_same_output("c_t6_run_test", "c_t6", "C-T6", "Wall hits", "C-R6", c_t6);
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
