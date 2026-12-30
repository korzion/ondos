#include "ondos/glove_controller/capture_serial.h"

#include <cmath>
#include <cstdint>
#include <stdexcept>

#include "cli_options.h"
#include "text_parsing.h"

namespace ondos::glove_controller {
namespace {

double parse_positive_seconds(std::string_view text) {
  const auto parsed = detail::parse_double(text);
  if (!parsed || !std::isfinite(*parsed) || *parsed <= 0.0) {
    throw std::invalid_argument("invalid --seconds value: " + std::string(text));
  }
  return *parsed;
}

std::string_view strip_trailing_crlf(std::string_view line) {
  while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
    line.remove_suffix(1);
  }
  return line;
}

}  // namespace

CaptureLogSink::CaptureLogSink(const std::filesystem::path& out_file) {
  const std::filesystem::path parent = out_file.parent_path();
  if (!parent.empty()) {
    std::filesystem::create_directories(parent);
  }
  out_.open(out_file, std::ios::binary | std::ios::trunc);
  if (!out_) {
    throw std::runtime_error("cannot open output file for writing: " + out_file.string());
  }
}

void CaptureLogSink::on_bytes(std::string_view chunk) {
  if (!out_.is_open()) {
    return;
  }
  for (const std::string& raw : joiner_.add_bytes(chunk)) {
    const std::string decoded = decode_utf8_replace(raw);
    const std::string_view cleaned = strip_trailing_crlf(decoded);
    out_ << cleaned << '\n';
    out_.flush();
    ++line_count_;
  }
}

void CaptureLogSink::close() {
  if (out_.is_open()) {
    out_.flush();
    out_.close();
  }
}

std::size_t CaptureLogSink::line_count() const { return line_count_; }

CaptureOptions parse_capture_options(const std::vector<std::string>& args) {
  CaptureOptions options;
  std::vector<std::string> positional;

  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& arg = args[i];
    if (arg == "-h" || arg == "--help") {
      options.show_help = true;
      return options;
    }
    if (detail::matches_option(arg, "--seconds")) {
      options.seconds = parse_positive_seconds(detail::require_option_value(args, i, "--seconds"));
    } else if (detail::matches_option(arg, "--baud")) {
      options.baud_rate = detail::parse_positive_baud(detail::require_option_value(args, i, "--baud"));
    } else if (!arg.empty() && arg[0] == '-') {
      throw std::invalid_argument("unknown option: " + arg);
    } else {
      positional.push_back(arg);
    }
  }

  if (positional.size() != 2) {
    throw std::invalid_argument("expected positional arguments PORT OUT_FILE");
  }
  options.port = positional[0];
  options.out_file = std::filesystem::u8path(positional[1]);
  return options;
}

std::string capture_serial_usage() {
  return "Usage: capture_serial PORT OUT_FILE [--seconds 70] [--baud 115200]";
}

}  // namespace ondos::glove_controller
