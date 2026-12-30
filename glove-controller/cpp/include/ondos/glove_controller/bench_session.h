// Bench test drivers (B-T1..B-T4), session log sink, B-T1 log splitter, and CLI option parser
// (port of glove-controller/tools/bench_session.py and serial_port.py constants, #296).
#pragma once

#include <array>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/line_joiner.h"

namespace ondos::glove_controller {

// Same as SERIAL_BAUD_RATE of both firmwares and glove-controller/tools/serial_port.py.
inline constexpr unsigned kDefaultBaudRate = 115200;

// Timing constants matching glove-controller/tools/bench_session.py (see fixtures/B-T1..B-T4/README.md).
inline constexpr double kVibrationSettleS = 0.6;
inline constexpr double kPatternMaxS = 1.0;
inline constexpr double kCaseTailS = 0.5;
inline constexpr double kConnectedSettleS = 3.0;
inline constexpr double kAfterOffS = 3.0;
inline constexpr double kBt1CaptureS = 65.0;
inline constexpr double kCalibrateSettleS = 2.5;
inline constexpr double kHoldMeasureS = 3.0;
inline constexpr double kTiltSettleS = 0.5;
inline constexpr double kTiltMeasureS = 2.0;
inline constexpr double kFinalTailWaitS = 0.5;

inline constexpr std::string_view kBt1GloveLogName = "glove.log";
inline constexpr std::string_view kBt1ReceiverLogName = "receiver.log";

struct TiltPrompt {
  std::string_view phase;
  std::string_view prompt;
};

inline constexpr std::array<TiltPrompt, 4> kBt4TiltPrompts = {{
    {"right", "Tilt the hand RIGHT (right side down) and hold it"},
    {"left", "Tilt the hand LEFT (left side down) and hold it"},
    {"forward", "Tilt the hand FORWARD (fingers down) and hold it"},
    {"back", "Tilt the hand BACK (fingers up) and hold it"},
}};

// What the test drivers need: write a command to the receiver, record a PC marker, wait, or prompt the operator.
class Bench {
 public:
  virtual ~Bench() = default;
  virtual void ask(std::string_view message) = 0;
  virtual void note(std::string_view text) = 0;
  virtual void send(std::string_view command) = 0;
  virtual void wait(double seconds) = 0;
};

void run_b_t1(Bench& bench);
void run_b_t2(Bench& bench, const std::vector<bt2::HapticCase>& cases);
void run_b_t3(Bench& bench);
void run_b_t4(Bench& bench);

struct Bt1LogPaths {
  std::filesystem::path glove;
  std::filesystem::path receiver;
};

// Splits capture_file into glove.log and receiver.log next to capture_file (what run_test B-T1 reads).
Bt1LogPaths write_b_t1_logs(const std::filesystem::path& capture_file);

// Single-threaded log writer for bench_session: joins serial byte chunks per board, strips whitespace, skips blank
// lines, stamps elapsed seconds from start, and flushes every entry to capture.log.
class BenchLogSink {
 public:
  using Clock = std::function<double()>;

  BenchLogSink(const std::filesystem::path& out_file, Clock clock);

  // Records a PC marker or sent command with the current clock time.
  void note(std::string_view text);

  // Feeds raw serial bytes from kSourceGlove or kSourceReceiver; every complete non-empty line is written immediately.
  void on_serial_bytes(std::string_view source, std::string_view chunk);

  void close();

  [[nodiscard]] std::size_t glove_line_count() const;
  [[nodiscard]] std::size_t receiver_line_count() const;

 private:
  void write_entry(std::string_view source, std::string_view text, double t_s);

  Clock clock_;
  double start_s_ = 0.0;
  std::ofstream out_;
  LineJoiner glove_joiner_;
  LineJoiner receiver_joiner_;
  std::size_t glove_lines_ = 0;
  std::size_t receiver_lines_ = 0;
};

enum class BenchTestId { kBt1, kBt2, kBt3, kBt4 };

std::string_view to_string(BenchTestId test_id);

struct BenchOptions {
  BenchTestId test_id = BenchTestId::kBt1;
  std::string glove_port;
  std::string receiver_port;
  std::filesystem::path out_file;
  std::filesystem::path cases_file;
  unsigned baud_rate = kDefaultBaudRate;
  bool show_help = false;
};

// Parses CLI arguments (excluding argv[0]). Throws std::invalid_argument on bad or missing options.
BenchOptions parse_bench_options(const std::vector<std::string>& args, const std::filesystem::path& module_dir);
std::string bench_session_usage();

}  // namespace ondos::glove_controller
