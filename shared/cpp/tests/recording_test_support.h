// What the IF-09 tests share: an empty folder per test and small helpers to write and read files.
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/recording.h"

namespace ondos {

// Every test gets its own empty folder, so tests can run in parallel, also two runs of the test program at once
// (Debug and Release, two worktrees): the folder name has a random part that is different in every run.
class RecordingFiles : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    folder_ = std::filesystem::temp_directory_path() /
              (std::string("ondos_recording_") + std::to_string(std::random_device{}()) + "_" +
               info->test_suite_name() + "_" + info->name());
    std::filesystem::remove_all(folder_);
    std::filesystem::create_directories(folder_);
  }
  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  std::filesystem::path write_text(const std::string& name, const std::string& text) const {
    const std::filesystem::path path = folder_ / name;
    std::ofstream(path, std::ios::binary) << text;
    return path;
  }

  static std::string read_text(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
  }

  // Every line that is not blank, as JSON.
  static std::vector<Json> read_json_lines(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    std::vector<Json> lines;
    for (std::string text; std::getline(input, text);) {
      if (text.find_first_not_of(" \t\r\n") != std::string::npos) {
        lines.push_back(Json::parse(text));
      }
    }
    return lines;
  }

  // The text of the error that reading `text` as a recording (or fixture) throws; empty if it does not throw.
  [[nodiscard]] std::string recording_error(const std::string& text) const {
    try {
      read_recording(write_text("r.jsonl", text));
    } catch (const std::runtime_error& error) {
      return error.what();
    }
    return "";
  }
  [[nodiscard]] std::string fixture_error(const std::string& text) const {
    try {
      read_fixture(write_text("f.jsonl", text));
    } catch (const std::runtime_error& error) {
      return error.what();
    }
    return "";
  }

  std::filesystem::path folder_;
};

}  // namespace ondos
