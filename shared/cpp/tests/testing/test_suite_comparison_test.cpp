// Comparison test of the TestSuite port (#259, CONTRIBUTING, C++ port).
//
// The old Python runner (shared/testing/runner.py) ran the tests below on the same inputs; what it printed and its
// exit codes are saved in golden/test_suite/python_runner_golden.json (see golden/test_suite/README.md). The C++
// TestSuite runs the same tests and must print the same lines and return the same exit codes.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/test_suite.h"
#include "run_capture.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;
using test_support::replaced;
using test_support::run_main;

fs::path golden_dir() { return fs::weakly_canonical(fs::path(ONDOS_TEST_SUITE_GOLDEN_DIR)); }

const Json& python_golden() {
  static const Json golden = [] {
    std::ifstream input(golden_dir() / "python_runner_golden.json", std::ios::binary);
    return Json::parse(input);
  }();
  return golden;
}

// The same tests as the Python suite that made the golden data.
TestSuite make_suite() {
  TestSuite suite(golden_dir() / "module");
  suite.add("X-T1", "All checks pass", "X-R1", [](TestContext& t) {
    t.check("first", true);
    t.check("second with detail", true, "12.5 ms, limit 40 ms");
  });
  suite.add("X-T2", "One check fails", "X-R2", [](TestContext& t) {
    t.check("passes", 1 == 1);
    t.check("fails", false, "got 2");
    t.check("passes again", true, "");
  });
  suite.add("X-T3", "No checks", "", [](TestContext&) {});
  suite.add("X-T4", "Not implemented", "X-R4", [](TestContext& t) { t.not_implemented(); });
  suite.add("X-T5", "Missing input", "X-R5", [](TestContext& t) {
    t.check("before the missing file", true);
    (void)t.load_json("missing.json");
  });
  suite.add("X-T6", "Manual checks", "X-R6", [](TestContext& t) {
    t.checklist({"E-stop pressed", "LED red", "buzzer", "screen shows paused"});
  });
  suite.add("X-T7", "Inputs", "X-R7", [](TestContext& t) {
    t.check("json", t.load_json("data.json").at("limits").at("max_ms") == 40);
    const auto lines = t.load_jsonl("lines.jsonl").size();
    t.check("jsonl lines", lines == 3, std::to_string(lines));
    const auto rows = t.load_csv("table.csv").size();
    t.check("csv rows", rows == 6, std::to_string(rows));
  });
  suite.add("X-T8", "Other input folder", "X-R8",
            [](TestContext& t) { t.check("case", t.load_json("data.json").at("case") == "other folder"); });
  // Python: raise AssertionError("did not come online") after one check.
  suite.add("X-T9", "Assertion", "X-R9", [](TestContext& t) {
    t.check("first", true);
    throw std::runtime_error("did not come online");
  });
  return suite;
}

// Paths are printed with the platform's separator; the golden data has the Linux one.
std::string comparable(std::string out) {
  out = replaced(out, golden_dir().u8string(), "<GOLDEN>");
#ifdef _WIN32
  out = replaced(out, "\\", "/");
#endif
  return out;
}

TEST(TestSuiteComparison, PrintsTheSameLinesAndExitCodesAsThePythonRunner) {
  const auto& scenarios = python_golden().at("scenarios");
  ASSERT_EQ(scenarios.size(), 16U);
  for (const auto& scenario : scenarios) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    std::vector<std::string> args;
    for (const auto& arg : scenario.at("argv")) {
      args.push_back(replaced(arg.get<std::string>(), "<GOLDEN>", golden_dir().u8string()));
    }
    auto suite = make_suite();
    const auto result = run_main(suite, args, scenario.at("stdin").get<std::string>());
    EXPECT_EQ(result.exit_code, scenario.at("exit_code").get<int>());
    EXPECT_EQ(comparable(result.out), scenario.at("stdout").get<std::string>());
    // Usage errors go to stderr in both; their wording is argparse's and is not compared.
    EXPECT_EQ(result.err.empty(), scenario.at("stderr_empty").get<bool>());
  }
}

TEST(TestSuiteComparison, ReadsTheInputFilesAsThePythonRunner) {
  const auto& loads = python_golden().at("loads");
  TestContext t("X-T7", golden_dir() / "module" / "fixtures" / "X-T7", "127.0.0.1", 1883);

  EXPECT_EQ(t.load_json("data.json"), loads.at("json"));

  const auto lines = t.load_jsonl("lines.jsonl");
  ASSERT_EQ(lines.size(), loads.at("jsonl").size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    EXPECT_EQ(lines[i], loads.at("jsonl")[i]) << "line " << i;
  }

  const auto rows = t.load_csv("table.csv");
  ASSERT_EQ(rows.size(), loads.at("csv").size());
  for (std::size_t i = 0; i < rows.size(); ++i) {
    std::map<std::string, std::string> python_row;
    for (const auto& field : loads.at("csv")[i].items()) {
      // csv.DictReader gives None for a field missing in a short row; the C++ row has an empty text there.
      python_row[field.key()] = field.value().is_null() ? std::string() : field.value().get<std::string>();
    }
    EXPECT_EQ(rows[i], python_row) << "row " << i;
  }
}

}  // namespace
}  // namespace ondos
