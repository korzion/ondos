// A copy of a test's fixture folder that a unit test of run_test can edit.
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <utility>

#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

inline std::filesystem::path fixture_folder(const std::string& test_id) {
  return std::filesystem::u8path(ONDOS_E_FIXTURES_DIR) / test_id;
}

inline TestContext context_in(const std::filesystem::path& folder) {
  return TestContext(folder.filename().u8string(), folder, "", 0);
}

inline void write_text(const std::filesystem::path& file, const std::string& text) { std::ofstream(file) << text; }

class EditedFixture : public ::testing::Test {
 protected:
  explicit EditedFixture(std::string test_id) : test_id_(std::move(test_id)) {}

  void SetUp() override {
    const auto* test = ::testing::UnitTest::GetInstance()->current_test_info();
    folder_ = std::filesystem::temp_directory_path() / (std::string("ondos_run_test_") + test->name());
    std::filesystem::remove_all(folder_);
    std::filesystem::copy(fixture_folder(test_id_), folder_);
  }
  void TearDown() override { std::filesystem::remove_all(folder_); }

  std::filesystem::path folder_;

 private:
  std::string test_id_;
};

}  // namespace ondos::control_station::requirement_tests
