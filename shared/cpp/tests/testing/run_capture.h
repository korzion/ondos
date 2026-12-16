// Runs TestSuite::main as a program would and keeps what it printed (tests of #259).
#pragma once

#include <gtest/gtest.h>

#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "ondos/test_suite.h"

namespace ondos::test_support {

struct RunResult {
  int exit_code = -1;
  std::string out;
  std::string err;
};

// argv without the program name; stdin is what the operator types.
inline RunResult run_main(TestSuite& suite, const std::vector<std::string>& args, const std::string& stdin_text = {}) {
  std::vector<std::string> storage{"run_test"};
  storage.insert(storage.end(), args.begin(), args.end());
  std::vector<char*> argv;
  for (auto& arg : storage) {
    argv.push_back(arg.data());
  }
  std::istringstream input(stdin_text);
  auto* const old_stdin = std::cin.rdbuf(input.rdbuf());
  ::testing::internal::CaptureStdout();
  ::testing::internal::CaptureStderr();
  RunResult result;
  result.exit_code = suite.main(static_cast<int>(argv.size()), argv.data());
  std::cout.flush();
  std::cerr.flush();
  result.out = ::testing::internal::GetCapturedStdout();
  result.err = ::testing::internal::GetCapturedStderr();
  std::cin.rdbuf(old_stdin);
  return result;
}

// Every occurrence of from replaced by to.
inline std::string replaced(std::string text, const std::string& from, const std::string& to) {
  for (auto at = text.find(from); !from.empty() && at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
  return text;
}

}  // namespace ondos::test_support
