#include "pretend_options.h"

#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>
#include <vector>

namespace ondos::pretend {
namespace {

constexpr int kMaxTcpPort = 65535;

std::string value_after(const std::vector<std::string>& args, std::size_t option_index) {
  if (option_index + 1 >= args.size()) {
    throw std::runtime_error("option " + args[option_index] + " needs a value");
  }
  return args[option_index + 1];
}

std::uint16_t read_tcp_port(const std::string& option, const std::string& text) {
  int port = 0;
  const char* end = text.data() + text.size();
  const auto [ptr, ec] = std::from_chars(text.data(), end, port);
  if (ec != std::errc{} || ptr != end || port < 1 || port > kMaxTcpPort) {
    throw std::runtime_error("option " + option + " needs a port number from 1 to 65535, not \"" + text + "\"");
  }
  return static_cast<std::uint16_t>(port);
}

double read_number(const std::string& option, const std::string& text) {
  std::string_view slice(text);
  if (!slice.empty() && slice.front() == '+') {
    slice.remove_prefix(1);
    if (slice.empty() || slice.front() == '+' || slice.front() == '-') {
      throw std::runtime_error("option " + option + " needs a finite number, not \"" + text + "\"");
    }
  }
  double value = 0.0;
  const char* end = slice.data() + slice.size();
  const auto [ptr, ec] = std::from_chars(slice.data(), end, value);
  if (ec != std::errc{} || ptr != end || !std::isfinite(value)) {
    throw std::runtime_error("option " + option + " needs a finite number, not \"" + text + "\"");
  }
  return value;
}

}  // namespace

PretendOptions parse_options(const std::vector<std::string>& args) {
  PretendOptions options;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& option = args[i];
    if (option == "--help" || option == "-h") {
      options.is_help_requested = true;
    } else if (option == "--glove") {
      options.is_glove_connected = true;
    } else if (option == "--verbose" || option == "-v") {
      options.is_verbose = true;
    } else if (option == "--port") {
      options.port = read_tcp_port(option, value_after(args, i++));
    } else if (option == "--rate-hz") {
      options.rate_hz = read_number(option, value_after(args, i++));
      if (options.rate_hz <= 0.0) {
        throw std::runtime_error("option --rate-hz must be positive");
      }
    } else if (option == "--gap-every-s") {
      options.gap_every_s = read_number(option, value_after(args, i++));
      if (options.gap_every_s < 0.0) {
        throw std::runtime_error("option --gap-every-s must be >= 0");
      }
    } else if (option == "--gap-ms") {
      options.gap_ms = read_number(option, value_after(args, i++));
      if (options.gap_ms < 0.0) {
        throw std::runtime_error("option --gap-ms must be >= 0");
      }
    } else {
      throw std::runtime_error("unknown option " + option);
    }
  }
  return options;
}

std::string usage_text() {
  return "Usage: pretend_esp32 [options]\n"
         "  --port PORT         TCP port to listen on (default: 7000)\n"
         "  --rate-hz HZ        PlatformState / GloveDataFwd rate in Hz (default: 50)\n"
         "  --glove             send synthetic GloveDataFwd and GloveStatusFwd packets\n"
         "  --gap-every-s SEC   go quiet for --gap-ms once every SEC seconds (0 = never)\n"
         "  --gap-ms MS         length of each quiet gap in ms (default: 100)\n"
         "  -v, --verbose       log every packet received from the bridge\n"
         "  -h, --help          this text\n";
}

}  // namespace ondos::pretend
