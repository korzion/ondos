// Unit tests for B-T1 offline analysis (bt1_analysis.h / .cpp), ported from glove-controller/tests/test_bt1_analysis.py.
#include <gtest/gtest.h>

#include <cstdint>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ondos/glove_controller/bt1_analysis.h"

namespace ondos::glove_controller::bt1 {
namespace {

constexpr std::uint64_t kPeriodUs = 20'000;  // 50 Hz
constexpr int kCapturePackets = 3000;        // 60 s

struct LogPair {
  std::string glove;
  std::string receiver;
};

struct MakeLogsOptions {
  int packet_count = kCapturePackets;
  std::set<int> lost;
  std::uint64_t rtt_half_us = 5000;
  std::uint64_t rx_start_us = 1000;
  std::uint64_t glove_start_us = 500;
  std::string extra_glove;
  std::string extra_receiver;
};

LogPair make_logs(const MakeLogsOptions& opt = {}) {
  std::string glove;
  std::string receiver;
  for (int seq = 0; seq < opt.packet_count; ++seq) {
    const std::uint64_t tx_us = (opt.glove_start_us + static_cast<std::uint64_t>(seq) * kPeriodUs) % kClockModuloUs;
    glove += "tx," + std::to_string(seq) + "," + std::to_string(tx_us) + "\n";
    if (opt.lost.count(seq) > 0) {
      continue;
    }
    const std::uint64_t rx_us = (opt.rx_start_us + static_cast<std::uint64_t>(seq) * kPeriodUs) % kClockModuloUs;
    receiver += "rx," + std::to_string(seq) + "," + std::to_string(rx_us) + ",0.00,0.00,1\n";
    if (seq % kEchoSeqDivisor == 0) {
      const std::uint64_t echo_us = (tx_us + 2 * opt.rtt_half_us) % kClockModuloUs;
      glove += "echo," + std::to_string(seq) + "," + std::to_string(echo_us) + "\n";
    }
  }
  glove += opt.extra_glove;
  receiver += opt.extra_receiver;
  return {std::move(glove), std::move(receiver)};
}

Bt1Result result_of(const MakeLogsOptions& opt = {}) {
  const LogPair logs = make_logs(opt);
  return analyse(parse_glove_log(logs.glove), parse_receiver_log(logs.receiver));
}

GloveLog glove_log_with_delays_ms(const std::vector<double>& delays) {
  std::string text;
  for (std::size_t i = 0; i < delays.size(); ++i) {
    const std::size_t seq = i * 10;
    const std::uint64_t tx_us = static_cast<std::uint64_t>(i) * 1000;
    const std::uint64_t echo_us = tx_us + static_cast<std::uint64_t>(2000.0 * delays[i]);
    text += "tx," + std::to_string(seq) + "," + std::to_string(tx_us) + "\n";
    text += "echo," + std::to_string(seq) + "," + std::to_string(echo_us) + "\n";
  }
  return parse_glove_log(text);
}

TEST(Bt1Analysis, PerfectLink) {
  const Bt1Result result = result_of();
  EXPECT_EQ(result.sent_count, static_cast<std::size_t>(kCapturePackets));
  EXPECT_EQ(result.received_count, static_cast<std::size_t>(kCapturePackets));
  EXPECT_DOUBLE_EQ(result.loss_percent, 0.0);
  ASSERT_TRUE(result.rate_hz.has_value());
  EXPECT_NEAR(*result.rate_hz, 50.0, 0.01);
  EXPECT_NEAR(result.duration_s, (kCapturePackets - 1) * 0.02, 1e-9);
  EXPECT_EQ(result.delay_ms.size(), static_cast<std::size_t>(kCapturePackets / 10));
  ASSERT_TRUE(result.delay_p95_ms.has_value());
  EXPECT_DOUBLE_EQ(*result.delay_p95_ms, 5.0);
  EXPECT_TRUE(result.errors.empty());
  EXPECT_EQ(result.duplicate_count, 0U);
}

TEST(Bt1Analysis, LossCountsEverySentSeqThatDidNotArrive) {
  MakeLogsOptions opt;
  opt.lost = {5, 6, 1500, 2999};
  const Bt1Result result = result_of(opt);
  EXPECT_EQ(result.received_count, static_cast<std::size_t>(kCapturePackets - 4));
  EXPECT_NEAR(result.loss_percent, 100.0 * 4.0 / kCapturePackets, 1e-9);
}

TEST(Bt1Analysis, RefusedSendIsLostPacket) {
  MakeLogsOptions opt;
  opt.packet_count = 100;
  opt.extra_glove = "txfail,100,2500000\ntxfail,101,2520000\n";
  const Bt1Result result = result_of(opt);
  EXPECT_EQ(result.sent_count, 102U);
  EXPECT_EQ(result.received_count, 100U);
  EXPECT_NEAR(result.loss_percent, 100.0 * 2.0 / 102.0, 1e-9);
}

TEST(Bt1Analysis, RateFollowsArrivalsNotSending) {
  MakeLogsOptions opt;
  for (int seq = 0; seq < kCapturePackets; ++seq) {
    if (seq % 2 == 1 && seq != kCapturePackets - 1) {
      opt.lost.insert(seq);
    }
  }
  const Bt1Result result = result_of(opt);
  ASSERT_TRUE(result.rate_hz.has_value());
  EXPECT_NEAR(*result.rate_hz, 25.0, 0.05);
}

TEST(Bt1Analysis, ClocksMayWrapDuringCapture) {
  const std::uint64_t start_us = kClockModuloUs - 30'000'000;
  MakeLogsOptions opt;
  opt.glove_start_us = start_us;
  opt.rx_start_us = start_us + 3000;
  opt.rtt_half_us = 7000;
  const Bt1Result result = result_of(opt);
  EXPECT_NEAR(result.duration_s, (kCapturePackets - 1) * 0.02, 1e-9);
  ASSERT_TRUE(result.delay_p95_ms.has_value());
  EXPECT_DOUBLE_EQ(*result.delay_p95_ms, 7.0);
}

TEST(Bt1Analysis, TwoClocksDoNotNeedToAgree) {
  MakeLogsOptions opt;
  opt.glove_start_us = 0;
  opt.rx_start_us = 3'000'000'000ULL;
  const Bt1Result result = result_of(opt);
  ASSERT_TRUE(result.rate_hz.has_value());
  EXPECT_NEAR(*result.rate_hz, 50.0, 0.01);
}

TEST(Bt1Analysis, DuplicateArrivalCountsOnceAndDoesNotChangeDurationOrRate) {
  MakeLogsOptions opt;
  opt.packet_count = 100;
  const LogPair logs = make_logs(opt);
  const Bt1Result first = analyse(parse_glove_log(logs.glove), parse_receiver_log(logs.receiver));
  const Bt1Result later =
      analyse(parse_glove_log(logs.glove), parse_receiver_log(logs.receiver + "rx,7,99999999,0.00,0.00,1\n"));
  EXPECT_EQ(later.duplicate_count, 1U);
  EXPECT_EQ(later.received_count, 100U);
  EXPECT_DOUBLE_EQ(later.duration_s, first.duration_s);
  ASSERT_TRUE(first.rate_hz.has_value());
  ASSERT_TRUE(later.rate_hz.has_value());
  EXPECT_DOUBLE_EQ(*later.rate_hz, *first.rate_hz);
}

TEST(Bt1Analysis, ReceiverLogMayHoldForeignSeqs) {
  MakeLogsOptions opt;
  opt.packet_count = 100;
  opt.extra_receiver = "rx,5000,12345,0.00,0.00,1\n";
  const Bt1Result result = result_of(opt);
  EXPECT_EQ(result.received_count, 100U);
  EXPECT_DOUBLE_EQ(result.loss_percent, 0.0);
}

TEST(Bt1Analysis, DelayIsHalfRoundTripOnGloveClock) {
  const DelaySummary summary = delays_ms(parse_glove_log("tx,10,1000000\necho,10,1012000\n"));
  EXPECT_EQ(summary.unmatched_echo_count, 0U);
  ASSERT_EQ(summary.delay_ms.size(), 1U);
  EXPECT_DOUBLE_EQ(summary.delay_ms[0], 6.0);
}

TEST(Bt1Analysis, DelayAcrossGloveClockWrap) {
  const std::string text = "tx,10," + std::to_string(kClockModuloUs - 2000) + "\necho,10,6000\n";
  const DelaySummary summary = delays_ms(parse_glove_log(text));
  EXPECT_EQ(summary.unmatched_echo_count, 0U);
  ASSERT_EQ(summary.delay_ms.size(), 1U);
  EXPECT_DOUBLE_EQ(summary.delay_ms[0], 4.0);
}

TEST(Bt1Analysis, EchoMatchedToOwnAndLatestTx) {
  const DelaySummary own = delays_ms(parse_glove_log("tx,10,1000\ntx,11,21000\necho,10,11000\n"));
  ASSERT_EQ(own.delay_ms.size(), 1U);
  EXPECT_DOUBLE_EQ(own.delay_ms[0], 5.0);

  const DelaySummary latest = delays_ms(parse_glove_log("tx,10,1000\ntx,10,500000\necho,10,505000\n"));
  ASSERT_EQ(latest.delay_ms.size(), 1U);
  EXPECT_DOUBLE_EQ(latest.delay_ms[0], 2.5);
}

TEST(Bt1Analysis, UnmatchedEchoIsCountedAndNotMeasured) {
  const DelaySummary summary = delays_ms(parse_glove_log("echo,10,5000\n"));
  EXPECT_TRUE(summary.delay_ms.empty());
  EXPECT_EQ(summary.unmatched_echo_count, 1U);
}

TEST(Bt1Analysis, PercentileIsNearestRank) {
  std::vector<double> one_to_hundred;
  for (int n = 1; n <= 100; ++n) {
    one_to_hundred.push_back(static_cast<double>(n));
  }
  EXPECT_DOUBLE_EQ(percentile(one_to_hundred, 95.0), 95.0);
  EXPECT_DOUBLE_EQ(percentile({3.0, 1.0, 2.0}, 95.0), 3.0);
  EXPECT_DOUBLE_EQ(percentile({7.0}, 95.0), 7.0);

  std::vector<double> one_to_twenty;
  for (int n = 1; n <= 20; ++n) {
    one_to_twenty.push_back(static_cast<double>(n));
  }
  EXPECT_DOUBLE_EQ(percentile(one_to_twenty, 95.0), 19.0);
  EXPECT_THROW(percentile({}, 95.0), std::invalid_argument);
}

TEST(Bt1Analysis, FiveVsSixSlowEchoesOf100MoveP95) {
  std::vector<double> five_slow(95, 5.0);
  five_slow.insert(five_slow.end(), 5, 40.0);
  EXPECT_DOUBLE_EQ(percentile(delays_ms(glove_log_with_delays_ms(five_slow)).delay_ms, 95.0), 5.0);

  std::vector<double> six_slow(94, 5.0);
  six_slow.insert(six_slow.end(), 6, 40.0);
  EXPECT_DOUBLE_EQ(percentile(delays_ms(glove_log_with_delays_ms(six_slow)).delay_ms, 95.0), 40.0);
}

TEST(Bt1Analysis, GarbledAndForeignLinesAreIgnored) {
  const std::string glove_text =
      "ready,20:50:0d:2a:11:1c\n\nx,5,5\ntx,abc,5\ntx,5\ntx,70000,5\n7,12\nok,gameinfo_on,55\ntx,3,100\n";
  const GloveLog glove = parse_glove_log(glove_text);
  EXPECT_EQ(glove.sent_seqs, (std::vector<std::uint16_t>{3}));

  const ReceiverLog receiver = parse_receiver_log("rx,1\nrx,x,1,0,0,1\nrx,2,50,0.0,0.0,1\n");
  EXPECT_EQ(receiver.arrival_t_us, (std::vector<std::uint32_t>{50}));
}

TEST(Bt1Analysis, ErrorLinesCollectedWithTheirBoard) {
  const GloveLog glove = parse_glove_log("err,echo_queue_full\nerr,esp_now_init\n");
  EXPECT_EQ(glove.errors, (std::vector<std::string>{"glove: echo_queue_full", "glove: esp_now_init"}));

  const ReceiverLog receiver = parse_receiver_log("err,echo_send\n");
  EXPECT_EQ(receiver.errors, (std::vector<std::string>{"receiver: echo_send"}));
}

TEST(Bt1Analysis, EmptyLogsDoNotCrashAndReportFullLoss) {
  const Bt1Result result = analyse(parse_glove_log(""), parse_receiver_log(""));
  EXPECT_DOUBLE_EQ(result.loss_percent, 100.0);
  EXPECT_FALSE(result.rate_hz.has_value());
  EXPECT_FALSE(result.delay_p95_ms.has_value());
}

}  // namespace
}  // namespace ondos::glove_controller::bt1
