#include "pretend_options.h"

#include <charconv>
#include <cmath>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "bridge_options.h"

namespace ondos::pretend {
namespace {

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

struct SplitOption {
  std::string name;
  std::optional<std::string> inline_value;
};

SplitOption split_option(const std::string& arg) {
  const std::size_t eq = arg.find('=');
  if (eq == std::string::npos) {
    return SplitOption{arg, std::nullopt};
  }
  return SplitOption{arg.substr(0, eq), arg.substr(eq + 1)};
}

std::string option_value(const SplitOption& parsed, const std::vector<std::string>& args, std::size_t& index) {
  if (parsed.inline_value.has_value()) {
    return *parsed.inline_value;
  }
  return bridge::value_after(args, index++);
}

}  // namespace

PretendOptions parse_options(const std::vector<std::string>& args) {
  PretendOptions options;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const SplitOption parsed = split_option(args[i]);
    const std::string& option = parsed.name;
    if ((option == "--help" || option == "-h") && !parsed.inline_value.has_value()) {
      options.is_help_requested = true;
    } else if (option == "--glove" && !parsed.inline_value.has_value()) {
      options.is_glove_connected = true;
    } else if ((option == "--verbose" || option == "-v") && !parsed.inline_value.has_value()) {
      options.is_verbose = true;
    } else if (option == "--port") {
      options.port = static_cast<std::uint16_t>(bridge::read_tcp_port(option, option_value(parsed, args, i)));
    } else if (option == "--rate-hz") {
      options.rate_hz = read_number(option, option_value(parsed, args, i));
      if (options.rate_hz <= 0.0) {
        throw std::runtime_error("option --rate-hz must be positive");
      }
    } else if (option == "--gap-every-s") {
      options.gap_every_s = read_number(option, option_value(parsed, args, i));
      if (options.gap_every_s < 0.0) {
        throw std::runtime_error("option --gap-every-s must be >= 0");
      }
    } else if (option == "--gap-ms") {
      options.gap_ms = read_number(option, option_value(parsed, args, i));
      if (options.gap_ms < 0.0) {
        throw std::runtime_error("option --gap-ms must be >= 0");
      }
    } else {
      throw std::runtime_error("unknown option " + args[i]);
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
