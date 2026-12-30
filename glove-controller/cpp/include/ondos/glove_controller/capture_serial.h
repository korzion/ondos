// Line capture log sink and CLI option parser for capture_serial (port of glove-controller/tools/capture_serial.py,
// #296).
#pragma once

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/bench_session.h"
#include "ondos/glove_controller/line_joiner.h"

namespace ondos::glove_controller {

// 60 s of the test plus time to start and stop.
inline constexpr double kDefaultCaptureSeconds = 70.0;

// Joins raw serial bytes into lines, decodes UTF-8 (replacing invalid bytes), strips trailing \r/\n, writes each line
// with '\n', and flushes. Unfinished trailing bytes when closed are dropped (matching capture_serial.py).
class CaptureLogSink {
 public:
  explicit CaptureLogSink(const std::filesystem::path& out_file);

  void on_bytes(std::string_view chunk);
  void close();

  [[nodiscard]] std::size_t line_count() const;

 private:
  std::ofstream out_;
  LineJoiner joiner_;
  std::size_t line_count_ = 0;
};

struct CaptureOptions {
  std::string port;
  std::filesystem::path out_file;
  double seconds = kDefaultCaptureSeconds;
  unsigned baud_rate = kDefaultBaudRate;
  bool show_help = false;
};

// Parses CLI arguments (excluding argv[0]). Throws std::invalid_argument on bad or missing options.
CaptureOptions parse_capture_options(const std::vector<std::string>& args);
std::string capture_serial_usage();

}  // namespace ondos::glove_controller
