// Unit tests for B-T3 offline analysis (bt3_analysis.h / .cpp), ported from glove-controller/tests/test_bt2_bt3.py.
#include <gtest/gtest.h>

#include <algorithm>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ondos/glove_controller/bt3_analysis.h"

namespace ondos::glove_controller::bt3 {
namespace {

std::vector<LogEntry> make_rx_lines(double start_s, double end_s, double step_s = 0.02) {
  std::vector<LogEntry> entries;
  double t_s = start_s;
  int seq = 0;
  while (t_s <= end_s) {
    entries.push_back(LogEntry{t_s, "receiver",
                               "rx," + std::to_string(seq) + "," + std::to_string(static_cast<long long>(t_s * 1e6)) +
                                   ",0.00,0.00,1"});
    t_s += step_s;
    ++seq;
  }
  return entries;
}

struct DisconnectLogOptions {
  double off_s = 3.0;
  std::optional<double> pattern_after_s = 0.9;
  double rx_until_s = 6.0;
  std::optional<std::pair<double, double>> rx_gap;
  std::optional<double> pattern_before_s;
  bool with_ok = true;
};

std::vector<LogEntry> make_disconnect_log(const DisconnectLogOptions& opt = {}) {
  std::vector<LogEntry> entries;
  entries.push_back(LogEntry{0.1, "pc", "gameinfo on"});
  const std::vector<LogEntry> rx = make_rx_lines(0.2, opt.rx_until_s);
  for (const LogEntry& entry : rx) {
    if (opt.rx_gap.has_value() && entry.t_s > opt.rx_gap->first && entry.t_s < opt.rx_gap->second) {
      continue;
    }
    entries.push_back(entry);
  }
  entries.push_back(LogEntry{opt.off_s, "pc", "gameinfo off"});
  if (opt.with_ok) {
    entries.push_back(LogEntry{opt.off_s + 0.01, "receiver", "ok,gameinfo_off,1"});
  }
  if (opt.pattern_after_s.has_value()) {
    entries.push_back(LogEntry{opt.off_s + *opt.pattern_after_s, "glove", "motor_on,0,123456"});
  }
  if (opt.pattern_before_s.has_value()) {
    entries.push_back(LogEntry{*opt.pattern_before_s, "glove", "motor_on,0,100"});
  }
  std::stable_sort(entries.begin(), entries.end(),
                   [](const LogEntry& lhs, const LogEntry& rhs) { return lhs.t_s < rhs.t_s; });
  return entries;
}

TEST(Bt3Analysis, GoodDisconnect) {
  const DisconnectResult result = analyse(make_disconnect_log());
  EXPECT_TRUE(result.has_gameinfo_off);
  EXPECT_TRUE(result.has_ok_for_off);
  ASSERT_TRUE(result.pattern_delay_s.has_value());
  EXPECT_NEAR(*result.pattern_delay_s, 0.9, 1e-9);
  ASSERT_TRUE(result.max_gap_s.has_value());
  EXPECT_NEAR(*result.max_gap_s, 0.02, 1e-6);
  EXPECT_GT(result.rx_after_pattern_count, 100U);
  EXPECT_NEAR(result.time_after_pattern_s, 2.1, 1e-6);
  EXPECT_FALSE(result.is_pattern_played_before_off);
}

TEST(Bt3Analysis, TimeStartsAtGameinfoOffAndMeasuresLatePattern) {
  DisconnectLogOptions shifted;
  shifted.off_s = 4.0;
  shifted.pattern_after_s = 0.7;
  shifted.rx_until_s = 7.0;
  const DisconnectResult shifted_res = analyse(make_disconnect_log(shifted));
  ASSERT_TRUE(shifted_res.pattern_delay_s.has_value());
  EXPECT_NEAR(*shifted_res.pattern_delay_s, 0.7, 1e-9);

  DisconnectLogOptions late;
  late.pattern_after_s = 1.3;
  const DisconnectResult late_res = analyse(make_disconnect_log(late));
  ASSERT_TRUE(late_res.pattern_delay_s.has_value());
  EXPECT_NEAR(*late_res.pattern_delay_s, 1.3, 1e-9);
}

TEST(Bt3Analysis, NoPatternMeansNoDelay) {
  DisconnectLogOptions opt;
  opt.pattern_after_s = std::nullopt;
  const DisconnectResult result = analyse(make_disconnect_log(opt));
  EXPECT_FALSE(result.pattern_delay_s.has_value());
  EXPECT_EQ(result.rx_after_pattern_count, 0U);
}

TEST(Bt3Analysis, QuietWindowBeforeGameinfoOff) {
  DisconnectLogOptions inside_window;
  inside_window.pattern_before_s = 2.0;
  EXPECT_TRUE(analyse(make_disconnect_log(inside_window)).is_pattern_played_before_off);

  DisconnectLogOptions long_before;
  long_before.pattern_before_s = 0.3;
  EXPECT_FALSE(analyse(make_disconnect_log(long_before)).is_pattern_played_before_off);
}

TEST(Bt3Analysis, RxGapsIncludingBoundaries) {
  DisconnectLogOptions mid_gap;
  mid_gap.rx_gap = std::make_pair(4.0, 4.4);
  const DisconnectResult mid_res = analyse(make_disconnect_log(mid_gap));
  ASSERT_TRUE(mid_res.max_gap_s.has_value());
  EXPECT_GT(*mid_res.max_gap_s, 0.4);
  EXPECT_LT(*mid_res.max_gap_s, 0.5);

  DisconnectLogOptions start_gap;
  start_gap.rx_gap = std::make_pair(3.0, 3.6);
  const DisconnectResult start_res = analyse(make_disconnect_log(start_gap));
  ASSERT_TRUE(start_res.max_gap_s.has_value());
  EXPECT_GT(*start_res.max_gap_s, 0.6);
  EXPECT_LT(*start_res.max_gap_s, 0.7);

  DisconnectLogOptions end_gap;
  end_gap.rx_until_s = 4.0;
  std::vector<LogEntry> entries = make_disconnect_log(end_gap);
  entries.push_back(LogEntry{6.0, "pc", "gameinfo on"});
  const DisconnectResult end_res = analyse(entries);
  ASSERT_TRUE(end_res.max_gap_s.has_value());
  EXPECT_NEAR(*end_res.max_gap_s, 2.0, 0.05);
}

TEST(Bt3Analysis, MissingRxMissingOffOtherPatternAndErrors) {
  const std::vector<LogEntry> no_rx = {{1.0, "pc", "gameinfo off"}, {1.9, "glove", "motor_on,0,5"}};
  EXPECT_FALSE(analyse(no_rx).max_gap_s.has_value());

  const DisconnectResult no_off = analyse(make_rx_lines(0.0, 1.0));
  EXPECT_FALSE(no_off.has_gameinfo_off);
  EXPECT_FALSE(no_off.pattern_delay_s.has_value());

  DisconnectLogOptions no_pattern;
  no_pattern.pattern_after_s = std::nullopt;
  std::vector<LogEntry> other_pattern = make_disconnect_log(no_pattern);
  other_pattern.push_back(LogEntry{3.5, "glove", "motor_on,2,5"});
  EXPECT_FALSE(analyse(other_pattern).pattern_delay_s.has_value());

  std::vector<LogEntry> with_errors = make_disconnect_log();
  with_errors.push_back(LogEntry{1.0, "glove", "err,esp_now_init"});
  with_errors.push_back(LogEntry{1.1, "receiver", "err,rx_queue_full"});
  EXPECT_EQ(analyse(with_errors).errors,
            (std::vector<std::string>{"glove: err,esp_now_init", "receiver: err,rx_queue_full"}));
}

}  // namespace
}  // namespace ondos::glove_controller::bt3
