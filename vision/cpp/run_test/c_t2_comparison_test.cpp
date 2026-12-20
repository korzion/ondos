// Comparison test of C-T2 (#301, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py C-T2 --input <case>` ran on each input folder of golden/c_t2/cases/ and its output was
// saved in golden/c_t2/python_c_t2_golden.json (see the README next to it). The C++ C-T2 runs on the same folders and
// must print the same lines and end with the same exit code.
#include <gtest/gtest.h>

#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "c_tests.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {
namespace {

const std::string kGoldenDir = std::string(ONDOS_VISION_GOLDEN_DIR) + "/c_t2";

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(kGoldenDir + "/python_c_t2_golden.json");
    return Json::parse(input);
  }();
  return data;
}

struct RunResult {
  int exit_code = -1;
  std::string out;
};

RunResult run_c_t2(const std::string& input_dir) {
  TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("C-T2", "Delay", "C-R2", c_t2);
  std::vector<std::string> storage{"run_test", "C-T2", "--input", input_dir};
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

TEST(CT2Comparison, SameOutputAsPython) {
  ASSERT_FALSE(golden().at("cases").empty());
  for (const auto& expected : golden().at("cases")) {
    const std::string name = expected.at("name");
    const std::string input_dir = kGoldenDir + "/cases/" + name;
    const RunResult run = run_c_t2(input_dir);
    EXPECT_EQ(with_input_placeholder(run.out), expected.at("stdout").get<std::string>()) << name;
    EXPECT_EQ(run.exit_code, expected.at("exit_code").get<int>()) << name;
  }
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
