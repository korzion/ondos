// A new, empty folder for one test, deleted with what is in it when the test ends.
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <string>
#include <system_error>

namespace ondos::vision::tests {

class TempFolder {
 public:
  TempFolder() : path_(path_for_this_test()) {
    std::filesystem::remove_all(path_);
    std::filesystem::create_directories(path_);
  }
  ~TempFolder() {
    std::error_code ignored;
    std::filesystem::remove_all(path_, ignored);
  }
  TempFolder(const TempFolder&) = delete;
  TempFolder& operator=(const TempFolder&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  static std::filesystem::path path_for_this_test() {
    const ::testing::TestInfo* info = ::testing::UnitTest::GetInstance()->current_test_info();
    return std::filesystem::temp_directory_path() /
           ("ondos-vision-" + std::string(info->test_suite_name()) + "-" + info->name());
  }

  std::filesystem::path path_;
};

}  // namespace ondos::vision::tests
