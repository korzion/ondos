// Unit tests for bench_session drivers, BenchLogSink, write_b_t1_logs, and CLI parsing
// (ports bench driver tests from test_bt1_session.py, test_bt2_bt3.py, and test_bt4.py, #296).
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "ondos/glove_controller/bench_session.h"
#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/bt3_analysis.h"
#include "ondos/glove_controller/bt4_analysis.h"
#include "ondos/glove_controller/log_entry.h"
#include "ondos/glove_controller/session_log.h"

namespace ondos::glove_controller {
namespace {

struct BenchCall {
  std::string kind;
  std::variant<std::string, double> arg;

  bool operator==(const BenchCall& other) const { return kind == other.kind && arg == other.arg; }
};

class FakeBench : public Bench {
 public:
  void ask(std::string_view message) override { calls.push_back({"ask", std::string(message)}); }
  void note(std::string_view text) override { calls.push_back({"note", std::string(text)}); }
  void send(std::string_view command) override { calls.push_back({"send", std::string(command)}); }
  void wait(double seconds) override { calls.push_back({"wait", seconds}); }

  std::vector<BenchCall> calls;
};

class TempDir {
 public:
  explicit TempDir(const std::string& label) {
    const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
    path_ = std::filesystem::temp_directory_path() / ("ondos_bench_test_" + label + "_" + std::to_string(stamp));
    std::filesystem::create_directories(path_);
  }

  ~TempDir() {
    std::error_code ec;
    std::filesystem::remove_all(path_, ec);
  }

  const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

std::string read_all(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

TEST(BenchSession, Bt1AsksThenWaitsForCapture) {
  FakeBench bench;
  run_b_t1(bench);
  ASSERT_EQ(bench.calls.size(), 4U);
  EXPECT_EQ(bench.calls[0].kind, "ask");
  EXPECT_EQ(bench.calls[1], (BenchCall{"note", std::string("b_t1_start")}));
  EXPECT_EQ(bench.calls[2], (BenchCall{"wait", kBt1CaptureS}));
  EXPECT_EQ(bench.calls[3], (BenchCall{"note", std::string("b_t1_end")}));
  EXPECT_GE(kBt1CaptureS, 58.0 + 5.0);
}

TEST(BenchSession, Bt1WritesGloveAndReceiverLogs) {
  TempDir dir("bt1_split");
  const std::filesystem::path capture = dir.path() / "capture.log";
  const std::vector<LogEntry> entries{
      {0.0, "pc", "b_t1_start"},
      {0.1, "glove", "tx,1,1000"},
      {0.11, "glove", "tx,2,21000"},
      {0.12, "glove", "echo,1,4000"},
      {0.2, "receiver", "rx,1,500,0.00,0.00,1"},
      {0.21, "receiver", "rx,2,20500,0.00,0.00,1"},
  };
  {
    std::ofstream out(capture, std::ios::binary);
    for (const LogEntry& entry : entries) {
      out << format_entry(entry) << '\n';
    }
  }
  const Bt1LogPaths paths = write_b_t1_logs(capture);
  EXPECT_EQ(paths.glove.filename().string(), "glove.log");
  EXPECT_EQ(paths.receiver.filename().string(), "receiver.log");
  EXPECT_EQ(read_all(paths.glove), "tx,1,1000\ntx,2,21000\necho,1,4000\n");
  EXPECT_EQ(read_all(paths.receiver), "rx,1,500,0.00,0.00,1\nrx,2,20500,0.00,0.00,1\n");
}

TEST(BenchSession, Bt2SendsVibrationBeforeEveryHapticAndWaits) {
  FakeBench bench;
  run_b_t2(bench, {bt2::HapticCase{1, 100, 0, true}, bt2::HapticCase{3, 60, 300, false}});
  const std::vector<BenchCall> expected{
      {"note", std::string("case,0,1,100,0,1")},
      {"send", std::string("vibration on")},
      {"wait", kVibrationSettleS},
      {"send", std::string("haptic,1,100,0")},
      {"wait", kPatternMaxS + kCaseTailS},
      {"note", std::string("case,1,3,60,300,0")},
      {"send", std::string("vibration off")},
      {"wait", kVibrationSettleS},
      {"send", std::string("haptic,3,60,300")},
      {"wait", kPatternMaxS + kCaseTailS},
      {"send", std::string("vibration on")},
  };
  EXPECT_EQ(bench.calls, expected);
}

TEST(BenchSession, Bt2WaitsForLongDuration) {
  FakeBench bench;
  run_b_t2(bench, {bt2::HapticCase{1, 100, 3000, true}});
  const BenchCall want{"wait", 3.0 + kCaseTailS};
  EXPECT_NE(std::find(bench.calls.begin(), bench.calls.end(), want), bench.calls.end());
}

TEST(BenchSession, Bt3StopsGameInfoThenRestarts) {
  FakeBench bench;
  run_b_t3(bench);
  const std::vector<BenchCall> expected{
      {"send", std::string("gameinfo on")},
      {"wait", kConnectedSettleS},
      {"send", std::string("gameinfo off")},
      {"wait", kAfterOffS},
      {"send", std::string("gameinfo on")},
  };
  EXPECT_EQ(bench.calls, expected);
  EXPECT_GT(kConnectedSettleS, bt3::kQuietBeforeOffS);
  EXPECT_GE(kAfterOffS, bt3::kDisconnectLimitS + bt3::kMinTimeAfterPatternS);
}

TEST(BenchSession, Bt4RunsPhasesInAnalysisOrderWithCalibrations) {
  FakeBench bench;
  run_b_t4(bench);

  std::vector<std::string> phase_notes;
  std::vector<std::string> sends;
  int ask_count = 0;
  int phase_end_count = 0;
  for (const BenchCall& call : bench.calls) {
    if (call.kind == "ask") {
      ++ask_count;
    } else if (call.kind == "send") {
      sends.push_back(std::get<std::string>(call.arg));
    } else if (call.kind == "note") {
      const std::string& text = std::get<std::string>(call.arg);
      if (text == "phase_end") {
        ++phase_end_count;
      } else {
        phase_notes.push_back(text);
      }
    }
  }

  std::vector<std::string> expected_phases;
  for (std::string_view phase : bt4::kPhases) {
    expected_phases.push_back("phase," + std::string(phase));
  }
  EXPECT_EQ(phase_notes, expected_phases);
  EXPECT_EQ(phase_end_count, static_cast<int>(bt4::kPhases.size()));
  EXPECT_EQ(sends, (std::vector<std::string>{"vibration on", "calibrate", "calibrate"}));
  EXPECT_EQ(ask_count, 6);
  EXPECT_GT(kCalibrateSettleS, 1.0);
}

TEST(BenchSession, SinkCreatesParentFolderAndLogsJoinedLines) {
  TempDir dir("sink");
  const std::filesystem::path out_file = dir.path() / "new" / "B-T2" / "capture.log";
  double t_s = 10.0;
  auto clock = [&t_s]() {
    t_s += 0.1;
    return t_s;
  };

  BenchLogSink sink(out_file, clock);
  EXPECT_TRUE(std::filesystem::exists(out_file));
  sink.on_serial_bytes(kSourceGlove, "haptic_rx,1,100\r\nmotor_on,1,6");
  sink.on_serial_bytes(kSourceGlove, "x\n");
  sink.on_serial_bytes(kSourceReceiver, "ok,haptic,5\n\n");
  sink.note("haptic,1,100,0");
  sink.close();

  EXPECT_EQ(sink.glove_line_count(), 2U);
  EXPECT_EQ(sink.receiver_line_count(), 1U);

  const std::vector<LogEntry> parsed = parse_log(read_all(out_file));
  ASSERT_EQ(parsed.size(), 4U);
  EXPECT_EQ(parsed[0].source, "glove");
  EXPECT_EQ(parsed[0].text, "haptic_rx,1,100");
  EXPECT_EQ(parsed[1].source, "glove");
  EXPECT_EQ(parsed[1].text, "motor_on,1,6x");
  EXPECT_EQ(parsed[2].source, "receiver");
  EXPECT_EQ(parsed[2].text, "ok,haptic,5");
  EXPECT_EQ(parsed[3].source, "pc");
  EXPECT_EQ(parsed[3].text, "haptic,1,100,0");
}

TEST(BenchSession, ParsesCliOptionsAndDefaults) {
  const std::filesystem::path mod = "/repo/glove-controller";
  const BenchOptions opt = parse_bench_options({"B-T2", "--glove", "COM4", "--receiver=COM5"}, mod);
  EXPECT_EQ(opt.test_id, BenchTestId::kBt2);
  EXPECT_EQ(opt.glove_port, "COM4");
  EXPECT_EQ(opt.receiver_port, "COM5");
  EXPECT_EQ(opt.baud_rate, kDefaultBaudRate);
  EXPECT_EQ(opt.out_file, mod / "fixtures" / "B-T2" / "capture.log");
  EXPECT_EQ(opt.cases_file, mod / "fixtures" / "B-T2" / "haptic_cases.csv");

  const BenchOptions help = parse_bench_options({"--help"}, mod);
  EXPECT_TRUE(help.show_help);

  EXPECT_THROW(parse_bench_options({"B-T9", "--glove", "COM4", "--receiver", "COM5"}, mod), std::invalid_argument);
  EXPECT_THROW(parse_bench_options({"B-T1", "--glove", "COM4"}, mod), std::invalid_argument);
  EXPECT_THROW(parse_bench_options({"B-T1", "--glove", "COM4", "--receiver", "COM5", "--baud", "0"}, mod),
               std::invalid_argument);
}

}  // namespace
}  // namespace ondos::glove_controller
