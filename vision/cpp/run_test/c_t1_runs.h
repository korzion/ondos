// Runs C-T1 as `run_test C-T1 --input <folder>` does, for its unit and comparison tests.
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iostream>
#include <opencv2/core/utils/logger.hpp>
#include <string>
#include <vector>

#include "c_tests.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {

struct RunResult {
  int exit_code = -1;
  std::string out;
};

inline void write_inputs(const std::filesystem::path& folder, const Json& params, const Json& sheet) {
  std::ofstream(folder / "params.json") << params;
  std::ofstream(folder / "sheet.json") << sheet;
}

inline RunResult run_c_t1(const std::filesystem::path& input_dir) {
  TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("C-T1", "Position accuracy", "C-R1", c_t1);
  std::vector<std::string> arguments{"run_test", "C-T1", "--input", input_dir.string()};
  std::vector<char*> argv;
  for (std::string& argument : arguments) {
    argv.push_back(argument.data());
  }
  // A Debug build of OpenCV writes its INFO lines to stdout, between the lines of the test.
  cv::utils::logging::setLogLevel(cv::utils::logging::LOG_LEVEL_WARNING);
  ::testing::internal::CaptureStdout();
  RunResult run;
  run.exit_code = suite.main(static_cast<int>(argv.size()), argv.data());
  std::cout.flush();
  run.out = ::testing::internal::GetCapturedStdout();
  return run;
}

}  // namespace ondos::vision::requirement_tests
