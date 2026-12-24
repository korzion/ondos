// Unit tests for B-T2 offline analysis (bt2_analysis.h / .cpp), ported from glove-controller/tests/test_bt2_bt3.py.
#include <gtest/gtest.h>

#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/glove_controller/bt2_analysis.h"

namespace ondos::glove_controller::bt2 {
namespace {

constexpr const char* kCasesCsv =
    "pattern_id,intensity_pct,duration_ms,vibration_enabled\n"
    "1,100,0,1\n"
    "3,60,300,1\n"
    "2,100,0,0\n"
    "9,100,0,1\n"
    "4,0,0,1\n";

std::vector<LogEntry> case_entries(std::size_t index, const HapticCase& haptic_case,
                                   std::optional<std::uint64_t> rx_us = 1000,
                                   std::optional<std::uint64_t> motor_us = 1500, double t_s = 0.0,
                                   const std::vector<LogEntry>& extra = {}) {
  std::vector<LogEntry> entries;
  entries.push_back(LogEntry{t_s, "pc",
                             "case," + std::to_string(index) + "," + std::to_string(haptic_case.pattern_id) + "," +
                                 std::to_string(haptic_case.intensity_pct) + "," +
                                 std::to_string(haptic_case.duration_ms) + ",1"});
  if (rx_us.has_value()) {
    entries.push_back(LogEntry{t_s + 0.1, "glove",
                               "haptic_rx," + std::to_string(haptic_case.pattern_id) + "," + std::to_string(*rx_us)});
  }
  if (motor_us.has_value()) {
    entries.push_back(LogEntry{t_s + 0.1, "glove",
                               "motor_on," + std::to_string(haptic_case.pattern_id) + "," + std::to_string(*motor_us)});
  }
  entries.insert(entries.end(), extra.begin(), extra.end());
  return entries;
}

void expect_parse_error_contains(const std::string& csv_text, const std::string& expected_substring) {
  try {
    (void)parse_cases(csv_text);
    FAIL() << "Expected std::invalid_argument containing: " << expected_substring;
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find(expected_substring), std::string::npos) << error.what();
  }
}

TEST(Bt2Analysis, CasesFileIsRead) {
  const std::vector<HapticCase> cases = parse_cases(kCasesCsv);
  ASSERT_EQ(cases.size(), 5U);
  EXPECT_EQ(cases[1], (HapticCase{3, 60, 300, true}));
  EXPECT_TRUE(cases[0].expects_motor());
  EXPECT_TRUE(cases[1].expects_motor());
  EXPECT_FALSE(cases[2].expects_motor());
  EXPECT_FALSE(cases[3].expects_motor());
  EXPECT_FALSE(cases[4].expects_motor());
}

TEST(Bt2Analysis, WhenMotorIsExpectedToStart) {
  EXPECT_TRUE((HapticCase{1, 100, 0, true}).expects_motor());
  EXPECT_TRUE((HapticCase{4, 1, 0, true}).expects_motor());
  EXPECT_FALSE((HapticCase{1, 100, 0, false}).expects_motor());
  EXPECT_FALSE((HapticCase{1, 0, 0, true}).expects_motor());
  EXPECT_FALSE((HapticCase{5, 100, 0, true}).expects_motor());
  EXPECT_FALSE((HapticCase{9, 100, 0, true}).expects_motor());
  EXPECT_TRUE((HapticCase{2, 100, 0, true}).expects_motor());
}

TEST(Bt2Analysis, BadCasesFileIsRefusedWithReason) {
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms\n1,100,0\n", "no column vibration_enabled");
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms,vibration_enabled\n0,100,0,1\n", "disconnected");
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,101,0,1\n",
                              "intensity_pct 0-100");
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,100,70000,1\n",
                              "duration_ms 0-65535");
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms,vibration_enabled\n1,100,0,maybe\n",
                              "must be 0 or 1");
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms,vibration_enabled\nx,100,0,1\n",
                              "haptic_cases.csv line 2: invalid literal for int() with base 10: 'x'");
  expect_parse_error_contains("pattern_id,intensity_pct,duration_ms,vibration_enabled\n4294967297,100,0,1\n",
                              "disconnected");
}

TEST(Bt2Analysis, DelayIsDifferenceOfTwoGloveTimes) {
  const HapticCase haptic_case{1, 100, 0, true};
  const CaseResult result = analyse({haptic_case}, case_entries(0, haptic_case, 10'000, 10'750))[0];
  ASSERT_TRUE(result.delay_ms.has_value());
  EXPECT_DOUBLE_EQ(*result.delay_ms, 0.75);
  EXPECT_EQ(result.haptic_rx_count, 1U);
  EXPECT_EQ(result.motor_on_count, 1U);
}

TEST(Bt2Analysis, DelayAcrossGloveClockWrap) {
  const HapticCase haptic_case{2, 100, 0, true};
  const CaseResult result = analyse({haptic_case}, case_entries(0, haptic_case, kClockModuloUs - 200, 400))[0];
  ASSERT_TRUE(result.delay_ms.has_value());
  EXPECT_DOUBLE_EQ(*result.delay_ms, 0.6);
}

TEST(Bt2Analysis, SlowMotorIsMeasuredAndMissingMotorHasNoDelay) {
  const HapticCase haptic_case{1, 100, 0, true};
  const CaseResult slow = analyse({haptic_case}, case_entries(0, haptic_case, 0, 150'000))[0];
  ASSERT_TRUE(slow.delay_ms.has_value());
  EXPECT_DOUBLE_EQ(*slow.delay_ms, 150.0);

  const CaseResult none = analyse({haptic_case}, case_entries(0, haptic_case, 1000, std::nullopt))[0];
  EXPECT_FALSE(none.delay_ms.has_value());
  EXPECT_EQ(none.motor_on_count, 0U);
}

TEST(Bt2Analysis, LinesOfEachCaseStayWithTheirCase) {
  const HapticCase first{1, 100, 0, true};
  const HapticCase second{2, 100, 0, false};
  std::vector<LogEntry> entries = case_entries(0, first, 100, 600);
  const std::vector<LogEntry> second_entries = case_entries(1, second, 5000, std::nullopt, 2.0);
  entries.insert(entries.end(), second_entries.begin(), second_entries.end());

  const std::vector<CaseResult> results = analyse({first, second}, entries);
  EXPECT_EQ(results[0].motor_on_count, 1U);
  EXPECT_EQ(results[1].motor_on_count, 0U);
  EXPECT_EQ(results[0].haptic_rx_count, 1U);
  EXPECT_EQ(results[1].haptic_rx_count, 1U);
}

TEST(Bt2Analysis, OtherPatternMotorOnAndHapticRxHandling) {
  const HapticCase off_case{1, 100, 0, false};
  const LogEntry other_motor{0.2, "glove", "motor_on,3,9000"};
  const CaseResult motor_res =
      analyse({off_case}, case_entries(0, off_case, 1000, std::nullopt, 0.0, {other_motor}))[0];
  EXPECT_FALSE(motor_res.delay_ms.has_value());
  EXPECT_EQ(motor_res.motor_on_count, 1U);

  const HapticCase on_case{1, 100, 0, true};
  const LogEntry other_rx{0.05, "glove", "haptic_rx,3,500"};
  const CaseResult rx_res = analyse({on_case}, case_entries(0, on_case, 10'000, 10'400, 0.0, {other_rx}))[0];
  EXPECT_EQ(rx_res.haptic_rx_count, 1U);
  ASSERT_TRUE(rx_res.delay_ms.has_value());
  EXPECT_DOUBLE_EQ(*rx_res.delay_ms, 0.4);
}

TEST(Bt2Analysis, UnreceivedAndUnrunCasesAndBoardErrors) {
  const HapticCase haptic_case{1, 100, 0, true};
  EXPECT_EQ(analyse({haptic_case}, case_entries(0, haptic_case, std::nullopt, std::nullopt))[0].haptic_rx_count, 0U);

  const CaseResult unrun = analyse({haptic_case}, {})[0];
  EXPECT_EQ(unrun.haptic_rx_count, 0U);
  EXPECT_EQ(unrun.motor_on_count, 0U);

  const CaseResult glove_err =
      analyse({haptic_case}, case_entries(0, haptic_case, 1000, 1500, 0.0, {{0.3, "glove", "err,echo_queue_full"}}))[0];
  EXPECT_EQ(glove_err.error_lines, (std::vector<std::string>{"glove: err,echo_queue_full"}));

  const CaseResult rx_err =
      analyse({haptic_case}, case_entries(0, haptic_case, 1000, 1500, 0.0, {{0.3, "receiver", "err,haptic_send"}}))[0];
  EXPECT_EQ(rx_err.error_lines, (std::vector<std::string>{"receiver: err,haptic_send"}));

  const HapticCase off_case{1, 100, 0, false};
  const CaseResult receiver_motor =
      analyse({off_case}, case_entries(0, off_case, 1000, std::nullopt, 0.0, {{0.3, "receiver", "motor_on,1,5"}}))[0];
  EXPECT_EQ(receiver_motor.motor_on_count, 0U);
}

}  // namespace
}  // namespace ondos::glove_controller::bt2
