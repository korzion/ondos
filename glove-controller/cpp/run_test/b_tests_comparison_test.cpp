// Comparison test of the B requirement tests (#295, CONTRIBUTING, C++ port).
//
// `python glove-controller/run_test.py <TEST-ID> --input <folder>` ran on each case of
// golden/run_test/python_run_test_golden.json and its output was saved there (see the README next to it): the
// committed captures of fixtures/B-T1 … B-T4, the other runs of B-T2 and B-T4, and the inputs of the run_test cases of
// the Python unit tests. The C++ tests run on the same inputs and must print the same lines and end with the same exit
// code.
#include <gtest/gtest.h>

#include <cctype>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <string>
#include <vector>

#include "b_test_scenarios.h"
#include "b_tests.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::glove_controller::requirement_tests {
namespace {

namespace fs = std::filesystem;

const fs::path kGoldenFile = fs::u8path(ONDOS_GLOVE_GOLDEN_DIR) / "run_test" / "python_run_test_golden.json";
const fs::path kFixturesDir = fs::u8path(ONDOS_MODULE_DIR) / "fixtures";

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(kGoldenFile);
    return Json::parse(input);
  }();
  return data;
}

struct RunResult {
  int exit_code = -1;
  std::string out;
};

RunResult run_test(const std::string& test_id, const fs::path& input_dir) {
  TestSuite suite(ONDOS_MODULE_DIR);
  add_b_tests(suite);
  std::vector<std::string> storage{"run_test", test_id, "--input", input_dir.u8string()};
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

void replace_all(std::string& text, const std::string& from, const std::string& to) {
  for (auto at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size())) {
    text.replace(at, from.size(), to);
  }
}

// The golden output has <INPUT> for the input folder, which the runner prints as it is on this platform (Windows
// with backslashes); a file in it is written <INPUT>/name.
std::string with_input_placeholder(std::string text, const fs::path& input_dir) {
  replace_all(text, fs::weakly_canonical(fs::absolute(input_dir)).u8string(), "<INPUT>");
  replace_all(text, "<INPUT>\\", "<INPUT>/");
  return text;
}

// A folder of its own for one case, removed afterwards.
class CaseFolder {
 public:
  explicit CaseFolder(const std::string& name) : path_(fs::temp_directory_path() / fs::u8path("ondos_b_" + name)) {
    fs::remove_all(path_);
    fs::create_directories(path_);
  }
  ~CaseFolder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  CaseFolder(const CaseFolder&) = delete;
  CaseFolder& operator=(const CaseFolder&) = delete;

  [[nodiscard]] const fs::path& path() const { return path_; }

  void write(const std::string& name, const std::string& bytes) const {
    std::ofstream output(path_ / fs::u8path(name), std::ios::binary);
    output << bytes;
  }

 private:
  fs::path path_;
};

std::string folder_name(const std::string& test_id, const std::string& name) {
  std::string folder = test_id + "_" + name;
  for (char& character : folder) {
    if (!std::isalnum(static_cast<unsigned char>(character))) {
      character = '_';
    }
  }
  return folder;
}

TEST(BTestsComparison, SameOutputAsPython) {
  ASSERT_FALSE(golden().at("cases").empty());
  for (const auto& expected : golden().at("cases")) {
    const std::string test_id = expected.at("test_id");
    const std::string name = test_id + " " + expected.at("name").get<std::string>();
    const Json& spec = expected.at("spec");
    CaseFolder folder(folder_name(test_id, expected.at("name")));
    fs::path input_dir = folder.path();
    if (spec.value("fixture", false)) {
      const fs::path fixture = kFixturesDir / test_id;
      if (spec.contains("capture")) {
        for (const auto& file : fs::directory_iterator(fixture)) {
          if (file.is_regular_file() && file.path().extension() == ".csv") {
            fs::copy_file(file.path(), folder.path() / file.path().filename());
          }
        }
        fs::copy_file(fixture / fs::u8path(spec.at("capture").get<std::string>()), folder.path() / "capture.log");
      } else {
        input_dir = fixture;
      }
    } else if (!spec.value("empty", false)) {
      const auto files = scenarios::input_files(test_id, spec);
      ASSERT_EQ(files.size(), expected.at("input_fnv1a64").size()) << name;
      for (const auto& [file_name, bytes] : files) {
        EXPECT_EQ(scenarios::fnv1a64(bytes), expected.at("input_fnv1a64").at(file_name).get<std::string>())
            << name << ": " << file_name << " is not the file the Python helper wrote";
        folder.write(file_name, bytes);
      }
    }
    const RunResult run = run_test(test_id, input_dir);
    EXPECT_EQ(with_input_placeholder(run.out, input_dir), expected.at("stdout").get<std::string>()) << name;
    EXPECT_EQ(run.exit_code, expected.at("exit_code").get<int>()) << name;
  }
}

}  // namespace
}  // namespace ondos::glove_controller::requirement_tests
