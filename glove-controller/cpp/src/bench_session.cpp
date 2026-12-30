#include "ondos/glove_controller/bench_session.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <utility>

#include "ondos/glove_controller/log_entry.h"
#include "ondos/glove_controller/number_text.h"
#include "ondos/glove_controller/session_log.h"
#include "text_parsing.h"

namespace ondos::glove_controller {
namespace {

void measure_phase(Bench& bench, std::string_view phase, double seconds) {
  bench.note("phase," + std::string(phase));
  bench.wait(seconds);
  bench.note("phase_end");
}

std::string read_text_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open file: " + path.string());
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

void write_lines_file(const std::filesystem::path& path, const std::vector<std::string>& lines) {
  std::ofstream output(path, std::ios::binary | std::ios::trunc);
  if (!output) {
    throw std::runtime_error("cannot write file: " + path.string());
  }
  for (const std::string& line : lines) {
    output << line << '\n';
  }
  output.flush();
  if (!output) {
    throw std::runtime_error("failed writing file: " + path.string());
  }
}

std::optional<BenchTestId> parse_test_id(std::string_view text) {
  if (text == "B-T1") {
    return BenchTestId::kBt1;
  }
  if (text == "B-T2") {
    return BenchTestId::kBt2;
  }
  if (text == "B-T3") {
    return BenchTestId::kBt3;
  }
  if (text == "B-T4") {
    return BenchTestId::kBt4;
  }
  return std::nullopt;
}

unsigned parse_positive_baud(std::string_view text) {
  const auto parsed = detail::parse_int64(text);
  if (!parsed || *parsed <= 0 || *parsed > 10000000) {
    throw std::invalid_argument("invalid --baud value: " + std::string(text));
  }
  return static_cast<unsigned>(*parsed);
}

std::string require_option_value(const std::vector<std::string>& args, std::size_t& index, std::string_view name) {
  const std::string& arg = args[index];
  const std::string prefix = std::string(name) + "=";
  if (arg.rfind(prefix, 0) == 0) {
    return arg.substr(prefix.size());
  }
  if (index + 1 >= args.size()) {
    throw std::invalid_argument("missing value for " + std::string(name));
  }
  ++index;
  return args[index];
}

bool matches_option(std::string_view arg, std::string_view name) {
  if (arg == name) {
    return true;
  }
  return arg.size() > name.size() && arg.substr(0, name.size()) == name && arg[name.size()] == '=';
}

}  // namespace

void run_b_t1(Bench& bench) {
  bench.ask("Put the glove and the receiver 1 m apart (glove flashed with esp32-c3-bt1). Do not press RST while the "
            "capture runs. Press Enter to start the " +
            fixed_text(kBt1CaptureS, 0) + " s capture.");
  bench.note("b_t1_start");
  bench.wait(kBt1CaptureS);
  bench.note("b_t1_end");
}

void run_b_t2(Bench& bench, const std::vector<bt2::HapticCase>& cases) {
  for (std::size_t index = 0; index < cases.size(); ++index) {
    const bt2::HapticCase& c = cases[index];
    std::ostringstream marker;
    marker << bt2::kCaseMarker << ',' << index << ',' << c.pattern_id << ',' << c.intensity_pct << ',' << c.duration_ms
           << ',' << (c.is_vibration_enabled ? 1 : 0);
    bench.note(marker.str());
    bench.send(c.is_vibration_enabled ? "vibration on" : "vibration off");
    bench.wait(kVibrationSettleS);
    std::ostringstream command;
    command << "haptic," << c.pattern_id << ',' << c.intensity_pct << ',' << c.duration_ms;
    bench.send(command.str());
    bench.wait(std::max(static_cast<double>(c.duration_ms) / 1000.0, kPatternMaxS) + kCaseTailS);
  }
  bench.send("vibration on");  // leave the receiver as it starts
}

void run_b_t3(Bench& bench) {
  bench.send("gameinfo on");
  bench.wait(kConnectedSettleS);
  bench.send("gameinfo off");
  bench.wait(kAfterOffS);
  bench.send("gameinfo on");  // the glove is connected again
}

void run_b_t4(Bench& bench) {
  bench.send("vibration on");
  bench.wait(kVibrationSettleS);
  bench.ask("Rest the glove still in position A (on a fixed surface, not in the hand). Press Enter to calibrate");
  bench.send("calibrate");
  bench.wait(kCalibrateSettleS);
  measure_phase(bench, "hold_a", kHoldMeasureS);
  for (const TiltPrompt& entry : kBt4TiltPrompts) {
    bench.ask(std::string(entry.prompt) + ", then press Enter");
    bench.wait(kTiltSettleS);
    measure_phase(bench, entry.phase, kTiltMeasureS);
  }
  bench.ask("Put the glove in a different position B (at least 5 degrees away from A) and keep it still. Press Enter");
  bench.wait(kTiltSettleS);
  measure_phase(bench, "position_b", kTiltMeasureS);
  bench.send("calibrate");
  bench.wait(kCalibrateSettleS);
  measure_phase(bench, "hold_b", kHoldMeasureS);
}

Bt1LogPaths write_b_t1_logs(const std::filesystem::path& capture_file) {
  const SourceTexts texts = split_by_source(read_text_file(capture_file));
  const std::filesystem::path dir = capture_file.parent_path();
  Bt1LogPaths paths{dir / std::string(kBt1GloveLogName), dir / std::string(kBt1ReceiverLogName)};
  write_lines_file(paths.glove, texts.glove);
  write_lines_file(paths.receiver, texts.receiver);
  return paths;
}

BenchLogSink::BenchLogSink(const std::filesystem::path& out_file, Clock clock)
    : clock_(std::move(clock)), start_s_(clock_()) {
  const std::filesystem::path parent = out_file.parent_path();
  if (!parent.empty()) {
    std::filesystem::create_directories(parent);
  }
  out_.open(out_file, std::ios::binary | std::ios::trunc);
  if (!out_) {
    throw std::runtime_error("cannot open log file for writing: " + out_file.string());
  }
}

void BenchLogSink::note(std::string_view text) { write_entry(kSourcePc, text, clock_()); }

void BenchLogSink::on_serial_bytes(std::string_view source, std::string_view chunk) {
  LineJoiner* joiner = nullptr;
  std::size_t* counter = nullptr;
  if (source == kSourceGlove) {
    joiner = &glove_joiner_;
    counter = &glove_lines_;
  } else if (source == kSourceReceiver) {
    joiner = &receiver_joiner_;
    counter = &receiver_lines_;
  } else {
    throw std::invalid_argument("unknown bench serial source: " + std::string(source));
  }

  for (const std::string& raw : joiner->add_bytes(chunk)) {
    const double received_s = clock_();
    const std::string decoded = decode_utf8_replace(raw);
    const std::string_view trimmed = detail::trim_ascii(decoded);
    if (!trimmed.empty()) {
      write_entry(source, trimmed, received_s);
      ++(*counter);
    }
  }
}

void BenchLogSink::close() {
  if (out_.is_open()) {
    out_.flush();
    out_.close();
  }
}

std::size_t BenchLogSink::glove_line_count() const { return glove_lines_; }

std::size_t BenchLogSink::receiver_line_count() const { return receiver_lines_; }

void BenchLogSink::write_entry(std::string_view source, std::string_view text, double t_s) {
  if (!out_.is_open()) {
    return;
  }
  out_ << format_entry(LogEntry{t_s - start_s_, std::string(source), std::string(text)}) << '\n';
  out_.flush();
}

std::string_view to_string(BenchTestId test_id) {
  switch (test_id) {
    case BenchTestId::kBt1:
      return "B-T1";
    case BenchTestId::kBt2:
      return "B-T2";
    case BenchTestId::kBt3:
      return "B-T3";
    case BenchTestId::kBt4:
      return "B-T4";
  }
  return "B-T1";
}

BenchOptions parse_bench_options(const std::vector<std::string>& args, const std::filesystem::path& module_dir) {
  BenchOptions options;
  std::optional<BenchTestId> test_id;
  bool has_out = false;
  bool has_cases = false;

  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "-h" || arg == "--help") {
      options.show_help = true;
      return options;
    }
    if (matches_option(arg, "--glove")) {
      options.glove_port = require_option_value(args, i, "--glove");
    } else if (matches_option(arg, "--receiver")) {
      options.receiver_port = require_option_value(args, i, "--receiver");
    } else if (matches_option(arg, "--out")) {
      options.out_file = std::filesystem::u8path(require_option_value(args, i, "--out"));
      has_out = true;
    } else if (matches_option(arg, "--cases")) {
      options.cases_file = std::filesystem::u8path(require_option_value(args, i, "--cases"));
      has_cases = true;
    } else if (matches_option(arg, "--baud")) {
      options.baud_rate = parse_positive_baud(require_option_value(args, i, "--baud"));
    } else if (!arg.empty() && arg[0] == '-') {
      throw std::invalid_argument("unknown option: " + arg);
    } else if (!test_id) {
      test_id = parse_test_id(arg);
      if (!test_id) {
        throw std::invalid_argument("unknown test_id '" + arg + "' (expected B-T1, B-T2, B-T3, or B-T4)");
      }
    } else {
      throw std::invalid_argument("unexpected positional argument: " + arg);
    }
  }

  if (!test_id) {
    throw std::invalid_argument("missing test_id (B-T1, B-T2, B-T3, or B-T4)");
  }
  if (options.glove_port.empty()) {
    throw std::invalid_argument("missing required option --glove");
  }
  if (options.receiver_port.empty()) {
    throw std::invalid_argument("missing required option --receiver");
  }

  options.test_id = *test_id;
  if (!has_out) {
    options.out_file = module_dir / "fixtures" / std::string(to_string(options.test_id)) / "capture.log";
  }
  if (options.test_id == BenchTestId::kBt2 && !has_cases) {
    options.cases_file = module_dir / "fixtures" / "B-T2" / "haptic_cases.csv";
  }
  return options;
}

std::string bench_session_usage() {
  return "Usage: bench_session <B-T1|B-T2|B-T3|B-T4> --glove PORT --receiver PORT "
         "[--out FILE] [--cases FILE] [--baud 115200]";
}

}  // namespace ondos::glove_controller
