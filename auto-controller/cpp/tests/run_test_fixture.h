// Runs a test of run_test/ on its own params.json, for the unit tests of the tests themselves.
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::auto_controller::test_runner {

struct Outcome {
  bool passed = false;
  int failed_count = 0;
  std::string out;
};

inline Json json_from(const std::filesystem::path& path) {
  std::ifstream file(path);
  return Json::parse(file);
}

inline void expect_line(const Outcome& outcome, const std::string& text) {
  EXPECT_NE(outcome.out.find(text), std::string::npos) << "no '" << text << "' in\n" << outcome.out;
}

// Each test has its own input folder, folder_.
class RunTestFixture : public ::testing::Test {
 protected:
  void SetUp() override {
    folder_ = std::filesystem::temp_directory_path() / ("ondos_run_test_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder_);
  }
  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  static std::filesystem::path fixture_dir(const std::string& test_id) {
    return std::filesystem::path(ONDOS_MODULE_DIR) / "fixtures" / test_id;
  }
  static Json fixture(const std::string& test_id) { return json_from(fixture_dir(test_id) / "params.json"); }

  Outcome run(void (*test)(TestContext&), const Json& params) {
    std::ofstream(folder_ / "params.json") << params;
    TestContext context("D-T", folder_, "localhost", 0);
    ::testing::internal::CaptureStdout();
    test(context);
    return {context.all_passed(), context.failed_count(), ::testing::internal::GetCapturedStdout()};
  }

  std::filesystem::path folder_;
};

}  // namespace ondos::auto_controller::test_runner
