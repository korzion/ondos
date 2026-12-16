// Unit tests of TestSuite and TestContext (#259) for what the comparison test does not cover: the parts that are new
// in C++ (needs_hardware, duplicate ids), error texts, and the edge cases of reading inputs.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/test_suite.h"
#include "run_capture.h"

namespace ondos {
namespace {

namespace fs = std::filesystem;
using test_support::run_main;

// A fixture folder of the test's own under the system temp folder, removed afterwards.
class TempFolder {
 public:
  TempFolder() {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    path_ = fs::temp_directory_path() / (std::string("ondos-test-suite-") + info->name());
    fs::remove_all(path_);
    fs::create_directories(path_);
  }
  ~TempFolder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  TempFolder(const TempFolder&) = delete;
  TempFolder& operator=(const TempFolder&) = delete;
  TempFolder(TempFolder&&) = delete;
  TempFolder& operator=(TempFolder&&) = delete;

  void write(const std::string& name, const std::string& text) const {
    std::ofstream(path_ / name, std::ios::binary) << text;
  }
  [[nodiscard]] const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

TestContext context_in(const fs::path& folder) { return TestContext("X-T1", folder, "127.0.0.1", 1883); }

TEST(TestContext, CountsChecksAndReturnsTheirResult) {
  TestContext t = context_in(fs::temp_directory_path());
  ::testing::internal::CaptureStdout();
  EXPECT_TRUE(t.check("a", true));
  EXPECT_FALSE(t.check("b", false, "why"));
  const auto out = ::testing::internal::GetCapturedStdout();
  EXPECT_EQ(out, "  PASS  a\n  FAIL  b  (why)\n");
  EXPECT_EQ(t.check_count(), 2);
  EXPECT_EQ(t.failed_count(), 1);
  EXPECT_FALSE(t.all_passed());
}

TEST(TestContext, NoChecksIsNotAllPassed) {
  const TestContext t = context_in(fs::temp_directory_path());
  EXPECT_FALSE(t.all_passed());
  EXPECT_EQ(t.check_count(), 0);
}

TEST(TestContext, ChecklistWithoutAnOperatorFails) {
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Manual", "X-R1", [](TestContext& t) { t.checklist({"LED red"}); });
  const auto result = run_main(suite, {"X-T1"}, "");  // stdin closed
  EXPECT_EQ(result.exit_code, kExitFail);
  EXPECT_NE(result.out.find("FAIL  LED red  (operator)"), std::string::npos);
}

TEST(TestContext, ReadsJsonlWithBlankLinesAndCrlf) {
  TempFolder folder;
  folder.write("in.jsonl", "{\"a\": 1}\r\n\r\n  \n{\"a\": 2}");
  const auto lines = context_in(folder.path()).load_jsonl("in.jsonl");
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[1].at("a"), 2);
}

TEST(TestContext, BadJsonNamesTheFileAndLine) {
  TempFolder folder;
  folder.write("in.jsonl", "{\"a\": 1}\n{oops}\n");
  folder.write("in.json", "{oops");
  const TestContext t = context_in(folder.path());
  try {
    (void)t.load_jsonl("in.jsonl");
    FAIL() << "no error";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("in.jsonl:2: not JSON"), std::string::npos) << e.what();
  }
  try {
    (void)t.load_json("in.json");
    FAIL() << "no error";
  } catch (const std::runtime_error& e) {
    EXPECT_NE(std::string(e.what()).find("in.json: not JSON"), std::string::npos) << e.what();
  }
}

TEST(TestContext, CsvAsPythonsDictReader) {
  TempFolder folder;
  folder.write("in.csv", "a,b\n1,\"x\ny\"\n\n\"\",\"q\"\"q\"\n");
  const auto rows = context_in(folder.path()).load_csv("in.csv");
  ASSERT_EQ(rows.size(), 2U);
  EXPECT_EQ(rows[0].at("b"), "x\ny");
  EXPECT_EQ(rows[1].at("a"), "");
  EXPECT_EQ(rows[1].at("b"), "q\"q");
}

TEST(TestContext, CsvOfAnEmptyFileHasNoRows) {
  TempFolder folder;
  folder.write("in.csv", "");
  EXPECT_TRUE(context_in(folder.path()).load_csv("in.csv").empty());
}

TEST(TestContext, CsvRowLongerThanTheHeaderIsAnError) {
  TempFolder folder;
  folder.write("in.csv", "a,b\n1,2,3\n");
  EXPECT_THROW((void)context_in(folder.path()).load_csv("in.csv"), std::runtime_error);
}

TEST(TestContext, CsvWithAnOpenQuoteIsAnError) {
  TempFolder folder;
  folder.write("in.csv", "a\n\"never closed\n");
  EXPECT_THROW((void)context_in(folder.path()).load_csv("in.csv"), std::runtime_error);
}

TEST(TestSuite, NeedsHardwareIsSkippedWithExitCode3) {
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Real ESP32", "X-R1", [](TestContext& t) {
    t.check("before", true);
    t.needs_hardware("the ESP32 on a serial port");
  });
  const auto result = run_main(suite, {"X-T1"});
  EXPECT_EQ(result.exit_code, kExitNeedsHardware);
  EXPECT_NE(result.out.find("  SKIP  needs hardware: the ESP32 on a serial port\nX-T1: NEEDS HARDWARE\n"),
            std::string::npos)
      << result.out;
  EXPECT_EQ(result.out.find("X-T1: PASS"), std::string::npos);
}

TEST(TestSuite, AnyErrorInTheTestIsAFailedAssertionCheck) {
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Throws", "X-R1", [](TestContext& t) {
    t.check("before", true);
    throw std::logic_error("broken input");
  });
  const auto result = run_main(suite, {"X-T1"});
  EXPECT_EQ(result.exit_code, kExitFail);
  EXPECT_NE(result.out.find("  PASS  before\n  FAIL  assertion  (broken input)\nX-T1: FAIL  (1/2 checks)\n"),
            std::string::npos)
      << result.out;
}

TEST(TestSuite, AnErrorAsTheOnlyCheckStillCountsIt) {
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Throws first", "X-R1", [](TestContext&) { throw std::runtime_error(""); });
  const auto result = run_main(suite, {"X-T1"});
  EXPECT_EQ(result.exit_code, kExitFail);
  EXPECT_NE(result.out.find("  FAIL  assertion\nX-T1: FAIL  (0/1 checks)\n"), std::string::npos) << result.out;
}

TEST(TestSuite, ATestIdAddedTwiceIsABug) {
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "First", "", [](TestContext&) {});
  EXPECT_THROW(suite.add("X-T1", "Again", "", [](TestContext&) {}), std::invalid_argument);
}

TEST(TestSuite, InputOptionWithAnEqualsSign) {
  TempFolder folder;
  folder.write("data.json", "{\"n\": 7}");
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Input", "X-R1", [](TestContext& t) { t.check("n", t.load_json("data.json").at("n") == 7); });
  const auto result = run_main(suite, {"--input=" + folder.path().u8string(), "X-T1"});
  EXPECT_EQ(result.exit_code, kExitPass) << result.out;
}

TEST(TestSuite, HelpExitsWithZero) {
  TestSuite suite(fs::temp_directory_path());
  const auto result = run_main(suite, {"--help"});
  EXPECT_EQ(result.exit_code, kExitPass);
  EXPECT_EQ(result.out.rfind("usage: run_test", 0), 0U);
}

TEST(TestSuite, PortMustBeANumber) {
  TestSuite suite(fs::temp_directory_path());
  suite.add("X-T1", "Any", "", [](TestContext& t) { t.check("ran", true); });
  EXPECT_EQ(run_main(suite, {"X-T1", "--port", "1884"}).exit_code, kExitPass);
  EXPECT_EQ(run_main(suite, {"X-T1", "--port", "18a"}).exit_code, kExitNotImplemented);
  EXPECT_EQ(run_main(suite, {"X-T1", "--port"}).exit_code, kExitNotImplemented);
}

}  // namespace
}  // namespace ondos
