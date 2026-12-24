// Comparison test (CONTRIBUTING, C++ port): feeds identical logs and fixtures to the C++ B-T1..B-T4
// analyses and checks every output field against the Python golden data (tests/golden/bt_analyses/README.md).
#include <gtest/gtest.h>

#include <algorithm>
#include <charconv>
#include <cstddef>
#include <fstream>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/bt1_analysis.h"
#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/bt3_analysis.h"
#include "ondos/glove_controller/bt4_analysis.h"
#include "ondos/json.h"

namespace ondos::glove_controller {
namespace {

// Expected golden case counts documented in tests/golden/bt_analyses/README.md.
constexpr std::size_t kGoldenBt1CaseCount = 3;
constexpr std::size_t kGoldenBt2CaseCount = 4;
constexpr std::size_t kGoldenBt3CaseCount = 3;
constexpr std::size_t kGoldenBt4CaseCount = 3;

std::string read_text_file(const std::string& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("could not open file: " + path);
  }
  std::ostringstream buffer;
  buffer << file.rdbuf();
  return buffer.str();
}

std::string fixture_path(const std::string& relative) { return std::string(ONDOS_GLOVE_FIXTURES_DIR) + "/" + relative; }

Json load_golden() {
  std::ifstream file(std::string(ONDOS_BT_GOLDEN_DIR) + "/python_bt_analyses_golden.json");
  if (!file) {
    throw std::runtime_error("could not open golden file");
  }
  return Json::parse(file);
}

std::string trim_ascii(std::string_view text) {
  auto is_space = [](char ch) {
    return ch == ' ' || ch == '\t' || ch == '\r' || ch == '\n' || ch == '\v' || ch == '\f';
  };
  while (!text.empty() && is_space(text.front())) {
    text.remove_prefix(1);
  }
  while (!text.empty() && is_space(text.back())) {
    text.remove_suffix(1);
  }
  return std::string(text);
}

// Minimal test-only reader for committed capture.log files (session_log itself is ported in #295).
std::vector<LogEntry> parse_fixture_capture_log(const std::string& text) {
  std::vector<LogEntry> entries;
  std::size_t pos = 0;
  while (pos < text.size()) {
    std::size_t end = text.find('\n', pos);
    if (end == std::string::npos) {
      end = text.size();
    }
    std::string_view line(text.data() + pos, end - pos);
    if (!line.empty() && line.back() == '\r') {
      line.remove_suffix(1);
    }
    pos = (end < text.size()) ? end + 1 : end;

    const std::size_t tab1 = line.find('\t');
    if (tab1 == std::string_view::npos) {
      continue;
    }
    const std::size_t tab2 = line.find('\t', tab1 + 1);
    if (tab2 == std::string_view::npos) {
      continue;
    }

    const std::string_view t_str = line.substr(0, tab1);
    const std::string_view source = line.substr(tab1 + 1, tab2 - tab1 - 1);
    const std::string_view body = line.substr(tab2 + 1);
    if (source != kSourceGlove && source != kSourceReceiver && source != kSourcePc) {
      continue;
    }

    double t_s = 0.0;
    const auto [ptr, ec] = std::from_chars(t_str.data(), t_str.data() + t_str.size(), t_s);
    if (ec != std::errc{} || ptr != t_str.data() + t_str.size()) {
      continue;
    }
    entries.push_back(LogEntry{t_s, std::string(source), trim_ascii(body)});
  }
  std::stable_sort(entries.begin(), entries.end(),
                   [](const LogEntry& lhs, const LogEntry& rhs) { return lhs.t_s < rhs.t_s; });
  return entries;
}

std::vector<LogEntry> load_entries(const Json& item) {
  if (item.contains("capture_file")) {
    return parse_fixture_capture_log(read_text_file(fixture_path(item.at("capture_file").get<std::string>())));
  }
  std::vector<LogEntry> entries;
  for (const Json& raw : item.at("entries")) {
    entries.push_back(LogEntry{raw.at("t_s").get<double>(), raw.at("source").get<std::string>(),
                               raw.at("text").get<std::string>()});
  }
  return entries;
}

void expect_optional_double_eq(const std::optional<double>& actual, const Json& expected, const std::string& label) {
  SCOPED_TRACE(label);
  ASSERT_EQ(actual.has_value(), !expected.is_null());
  if (actual.has_value()) {
    EXPECT_DOUBLE_EQ(*actual, expected.get<double>());
  }
}

TEST(BtAnalysesComparison, Bt1MatchesPythonGolden) {
  const Json golden = load_golden();
  const Json& cases = golden.at("bt1_cases");
  ASSERT_EQ(cases.size(), kGoldenBt1CaseCount);

  for (const Json& item : cases) {
    SCOPED_TRACE(item.at("name").get<std::string>());
    const std::string glove_text = item.contains("glove_file")
                                       ? read_text_file(fixture_path(item.at("glove_file").get<std::string>()))
                                       : item.at("glove_text").get<std::string>();
    const std::string receiver_text = item.contains("receiver_file")
                                          ? read_text_file(fixture_path(item.at("receiver_file").get<std::string>()))
                                          : item.at("receiver_text").get<std::string>();

    const bt1::Bt1Result actual = bt1::analyse(bt1::parse_glove_log(glove_text), bt1::parse_receiver_log(receiver_text));
    const Json& expected = item.at("expected");

    EXPECT_EQ(actual.sent_count, expected.at("sent_count").get<std::size_t>());
    EXPECT_EQ(actual.received_count, expected.at("received_count").get<std::size_t>());
    EXPECT_DOUBLE_EQ(actual.loss_percent, expected.at("loss_percent").get<double>());
    EXPECT_DOUBLE_EQ(actual.duration_s, expected.at("duration_s").get<double>());
    expect_optional_double_eq(actual.rate_hz, expected.at("rate_hz"), "rate_hz");
    expect_optional_double_eq(actual.delay_p95_ms, expected.at("delay_p95_ms"), "delay_p95_ms");
    EXPECT_EQ(actual.unmatched_echo_count, expected.at("unmatched_echo_count").get<std::size_t>());
    EXPECT_EQ(actual.duplicate_count, expected.at("duplicate_count").get<std::size_t>());
    EXPECT_EQ(actual.errors, expected.at("errors").get<std::vector<std::string>>());

    const auto expected_delays = expected.at("delay_ms").get<std::vector<double>>();
    ASSERT_EQ(actual.delay_ms.size(), expected_delays.size());
    for (std::size_t i = 0; i < actual.delay_ms.size(); ++i) {
      EXPECT_DOUBLE_EQ(actual.delay_ms[i], expected_delays[i]) << "delay index " << i;
    }
  }
}

TEST(BtAnalysesComparison, Bt2MatchesPythonGolden) {
  const Json golden = load_golden();
  const Json& cases = golden.at("bt2_cases");
  ASSERT_EQ(cases.size(), kGoldenBt2CaseCount);

  for (const Json& item : cases) {
    SCOPED_TRACE(item.at("name").get<std::string>());
    const std::string csv_text = item.contains("cases_file")
                                     ? read_text_file(fixture_path(item.at("cases_file").get<std::string>()))
                                     : item.at("cases_csv").get<std::string>();
    const std::vector<bt2::HapticCase> parsed_cases = bt2::parse_cases(csv_text);
    const std::vector<bt2::CaseResult> actual = bt2::analyse(parsed_cases, load_entries(item));
    const Json& expected = item.at("expected");

    ASSERT_EQ(actual.size(), expected.size());
    for (std::size_t i = 0; i < actual.size(); ++i) {
      SCOPED_TRACE("case index " + std::to_string(i));
      const Json& exp = expected.at(i);
      const Json& exp_case = exp.at("case");
      EXPECT_EQ(actual[i].index, exp.at("index").get<std::size_t>());
      EXPECT_EQ(actual[i].haptic_case.pattern_id, exp_case.at("pattern_id").get<int>());
      EXPECT_EQ(actual[i].haptic_case.intensity_pct, exp_case.at("intensity_pct").get<int>());
      EXPECT_EQ(actual[i].haptic_case.duration_ms, exp_case.at("duration_ms").get<int>());
      EXPECT_EQ(actual[i].haptic_case.is_vibration_enabled, exp_case.at("is_vibration_enabled").get<bool>());
      EXPECT_EQ(actual[i].haptic_case.expects_motor(), exp_case.at("expects_motor").get<bool>());
      EXPECT_EQ(actual[i].haptic_rx_count, exp.at("haptic_rx_count").get<std::size_t>());
      EXPECT_EQ(actual[i].motor_on_count, exp.at("motor_on_count").get<std::size_t>());
      expect_optional_double_eq(actual[i].delay_ms, exp.at("delay_ms"), "delay_ms");
      EXPECT_EQ(actual[i].error_lines, exp.at("error_lines").get<std::vector<std::string>>());
    }
  }
}

TEST(BtAnalysesComparison, Bt3MatchesPythonGolden) {
  const Json golden = load_golden();
  const Json& cases = golden.at("bt3_cases");
  ASSERT_EQ(cases.size(), kGoldenBt3CaseCount);

  for (const Json& item : cases) {
    SCOPED_TRACE(item.at("name").get<std::string>());
    const bt3::DisconnectResult actual = bt3::analyse(load_entries(item));
    const Json& expected = item.at("expected");

    EXPECT_EQ(actual.has_gameinfo_off, expected.at("has_gameinfo_off").get<bool>());
    EXPECT_DOUBLE_EQ(actual.off_t_s, expected.at("off_t_s").get<double>());
    expect_optional_double_eq(actual.pattern_delay_s, expected.at("pattern_delay_s"), "pattern_delay_s");
    EXPECT_EQ(actual.is_pattern_played_before_off, expected.at("is_pattern_played_before_off").get<bool>());
    EXPECT_EQ(actual.has_ok_for_off, expected.at("has_ok_for_off").get<bool>());
    expect_optional_double_eq(actual.max_gap_s, expected.at("max_gap_s"), "max_gap_s");
    EXPECT_EQ(actual.rx_after_pattern_count, expected.at("rx_after_pattern_count").get<std::size_t>());
    EXPECT_DOUBLE_EQ(actual.time_after_pattern_s, expected.at("time_after_pattern_s").get<double>());
    EXPECT_EQ(actual.errors, expected.at("errors").get<std::vector<std::string>>());
  }
}

TEST(BtAnalysesComparison, Bt4MatchesPythonGolden) {
  const Json golden = load_golden();
  const Json& cases = golden.at("bt4_cases");
  ASSERT_EQ(cases.size(), kGoldenBt4CaseCount);

  for (const Json& item : cases) {
    SCOPED_TRACE(item.at("name").get<std::string>());
    const bt4::Bt4Result actual = bt4::analyse(load_entries(item));
    const Json& expected = item.at("expected");

    EXPECT_EQ(actual.calibrate_ack_count, expected.at("calibrate_ack_count").get<std::size_t>());
    EXPECT_EQ(actual.calibrate_motor_on, expected.at("calibrate_motor_on").get<std::vector<bool>>());
    EXPECT_EQ(actual.errors, expected.at("errors").get<std::vector<std::string>>());

    const Json& expected_readings = expected.at("readings");
    ASSERT_EQ(actual.readings.size(), expected_readings.size());
    for (const auto& [phase_name, exp] : expected_readings.items()) {
      SCOPED_TRACE("phase " + phase_name);
      ASSERT_EQ(actual.readings.count(phase_name), 1U);
      const bt4::PhaseReading& got = actual.readings.at(phase_name);
      EXPECT_EQ(got.sample_count, exp.at("sample_count").get<std::size_t>());
      EXPECT_DOUBLE_EQ(got.mean_x_deg, exp.at("mean_x_deg").get<double>());
      EXPECT_DOUBLE_EQ(got.mean_y_deg, exp.at("mean_y_deg").get<double>());
      EXPECT_DOUBLE_EQ(got.max_abs_x_deg, exp.at("max_abs_x_deg").get<double>());
      EXPECT_DOUBLE_EQ(got.max_abs_y_deg, exp.at("max_abs_y_deg").get<double>());
      EXPECT_EQ(got.is_calibrated_always, exp.at("is_calibrated_always").get<bool>());
      EXPECT_DOUBLE_EQ(bt4::position_b_difference_deg(got), exp.at("position_b_difference_deg").get<double>());
    }
  }
}

}  // namespace
}  // namespace ondos::glove_controller
