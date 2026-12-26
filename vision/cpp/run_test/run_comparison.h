// What the comparison tests of the C requirement tests share (CONTRIBUTING, C++ port): the golden output Python's
// run_test.py printed for each input folder, and a run of the C++ test on the same folder with its output captured.
#pragma once

#include <gtest/gtest.h>

#include <fstream>
#include <functional>
#include <iostream>
#include <map>
#include <opencv2/core/utils/logger.hpp>
#include <string>
#include <utility>
#include <vector>

#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {

// The golden output of one test: <folder>/python_<file_test>_golden.json.
inline const Json& golden(const std::string& folder, const std::string& file_test) {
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

inline RunResult run_test(const std::string& test_id, const std::string& title, const std::string& requirement,
                   const TestSuite::TestFunction& test, const std::string& input_dir) {
  TestSuite suite(ONDOS_MODULE_DIR);
  suite.add(test_id, title, requirement, test);
  std::vector<std::string> storage{"run_test", test_id, "--input", input_dir};
  std::vector<char*> argv;
  for (auto& argument : storage) {
    argv.push_back(argument.data());
  }
  // A Debug build of OpenCV writes its INFO lines to stdout, between the lines of the test (as in c_t1_runs.h).
  cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_WARNING);
  ::testing::internal::CaptureStdout();
  RunResult run;
  run.exit_code = suite.main(static_cast<int>(argv.size()), argv.data());
  std::cout.flush();
  run.out = ::testing::internal::GetCapturedStdout();
  return run;
}

// The first line names the input folder; the golden output has <INPUT> there. The folder is replaced as the runner
// prints it, which depends on the platform (Windows prints it with backslashes).
inline std::string with_input_placeholder(std::string text) {
  const std::string label = "inputs: ";
  const auto line_end = text.find('\n');
  const auto at = text.rfind(label, line_end);
  if (at != std::string::npos) {
    const auto start = at + label.size();
    text.replace(start, line_end - start, "<INPUT>");
  }
  return text;
}

// Output that changes from run to run (a time in it) made the same on both sides, before the comparison.
using OutputNormaliser = std::function<std::string(std::string)>;

// Runs the C++ test on every input folder of <folder>/cases/: it must print the lines Python printed there and end with
// the same exit code.
inline void expect_same_output(const std::string& folder, const std::string& file_test, const std::string& test_id,
                               const std::string& title, const std::string& requirement,
                               const TestSuite::TestFunction& test, const OutputNormaliser& normalised = {}) {
  const auto same = [&normalised](std::string text) { return normalised ? normalised(std::move(text)) : text; };
  const Json& cases = golden(folder, file_test).at("cases");
  ASSERT_FALSE(cases.empty());
  for (const auto& expected : cases) {
    const std::string name = expected.at("name");
    const std::string input_dir = std::string(ONDOS_VISION_GOLDEN_DIR) + "/" + folder + "/cases/" + name;
    const RunResult run = run_test(test_id, title, requirement, test, input_dir);
    EXPECT_EQ(same(with_input_placeholder(run.out)), same(expected.at("stdout").get<std::string>())) << name;
    EXPECT_EQ(run.exit_code, expected.at("exit_code").get<int>()) << name;
  }
}

}  // namespace ondos::vision::requirement_tests
