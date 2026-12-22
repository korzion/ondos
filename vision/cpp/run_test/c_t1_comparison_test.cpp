// Comparison test of C-T1 (#303, CONTRIBUTING, C++ port).
//
// `python vision/run_test.py C-T1 --input <case>` ran on the params.json and sheet.json of every case of
// golden/c_t1_run/python_c_t1_run_golden.json and its output was saved there (see the README next to it). The C++ C-T1
// runs on the same inputs and must print the same lines and end with the same exit code.
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <regex>
#include <string>
#include <vector>

#include "c_t1_runs.h"
#include "ondos/json.h"
#include "temp_folder.h"

namespace ondos::vision::requirement_tests {
namespace {

// The errors are printed with two decimals. Here (gcc) they are the same as Python's; another build of OpenCV may
// place a marker corner or a pixel a little differently, so the last decimal may move by one or two.
constexpr double kErrorToleranceMm = 0.025;

Json golden() {
  std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/c_t1_run/python_c_t1_run_golden.json");
  return Json::parse(input);
}

// The measured rate and its position depend on the computer that played the clip (Python) or on the virtual clock's
// milliseconds (C++), so they are left out; the check's result and its limit stay. c_t1_test.cpp checks the rate.
std::string without_measured_rate(const std::string& text) {
  static const std::regex rate(R"(lowest [0-9.]+ Hz at [^(]* \()");
  return std::regex_replace(text, rate, "lowest <RATE> (");
}

// The input folder as the runner prints it depends on the computer; the golden output has <INPUT> there.
std::string with_input_placeholder(std::string text, const std::filesystem::path& input_dir) {
  for (const std::string& folder : {input_dir.string(), input_dir.generic_string()}) {
    for (std::size_t at = text.find(folder); at != std::string::npos; at = text.find(folder, at)) {
      text.replace(at, folder.size(), "<INPUT>");
    }
  }
  // Windows writes the folder of <INPUT>/sheet.json with a backslash.
  static const std::regex separator(R"(<INPUT>\\)");
  return std::regex_replace(text, separator, "<INPUT>/");
}

// The lines with <NUMBER> for every number of two decimals (the errors in mm), and those numbers.
struct Output {
  explicit Output(const std::string& text) {
    static const std::regex two_decimals(R"([0-9]+\.[0-9]{2}(?![0-9]))");
    const std::string output = without_measured_rate(text);
    for (std::sregex_iterator found(output.begin(), output.end(), two_decimals), end; found != end; ++found) {
      numbers.push_back(std::stod(found->str()));
    }
    lines = std::regex_replace(output, two_decimals, "<NUMBER>");
  }

  std::string lines;
  std::vector<double> numbers;
};

void expect_same_output(const std::string& actual_text, const std::string& expected_text, const std::string& name) {
  const Output actual(actual_text);
  const Output expected(expected_text);
  EXPECT_EQ(actual.lines, expected.lines) << name;
  ASSERT_EQ(actual.numbers.size(), expected.numbers.size()) << name;
  for (std::size_t i = 0; i < actual.numbers.size(); ++i) {
    EXPECT_NEAR(actual.numbers[i], expected.numbers[i], kErrorToleranceMm) << name << ", number " << i;
  }
}

TEST(CT1Comparison, SameOutputAsPython) {
  const Json data = golden();
  ASSERT_FALSE(data.at("cases").empty());
  const tests::TempFolder folder;
  // The runner prints the canonical path; on Windows the temporary folder can have a short name (RUNNER~1) instead.
  const std::filesystem::path printed_dir = std::filesystem::weakly_canonical(folder.path());
  for (const Json& expected : data.at("cases")) {
    const std::string name = expected.at("name").get<std::string>();
    write_inputs(folder.path(), expected.at("params"), expected.value("sheet", data.at("sheet")));
    const RunResult run = run_c_t1(folder.path());
    expect_same_output(with_input_placeholder(run.out, printed_dir), expected.at("stdout").get<std::string>(), name);
    EXPECT_EQ(run.exit_code, expected.at("exit_code").get<int>()) << name;
  }
}

}  // namespace
}  // namespace ondos::vision::requirement_tests
