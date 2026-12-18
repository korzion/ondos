#include "program_support/program_support.h"

#include <charconv>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>

namespace ondos::control_station {
namespace {

constexpr std::string_view kMqttScheme = "mqtt://";
constexpr int kMinPort = 1;
constexpr int kMaxPort = 65535;
constexpr int kMaxArgumentCount = 2;  // the program name and the broker address
constexpr std::chrono::milliseconds kStopPollPeriod{50};

// A port is a whole number of 1..65535 and nothing else ("1884x" is not a port).
int parse_port(std::string_view text) {
  int port = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), port);
  if (error != std::errc{} || end != text.data() + text.size() || port < kMinPort || port > kMaxPort) {
    throw std::invalid_argument("not a port number: " + std::string(text));
  }
  return port;
}

volatile std::sig_atomic_t g_is_stop_requested = 0;

extern "C" void request_stop(int /*signal*/) { g_is_stop_requested = 1; }

}  // namespace

BusOptions parse_broker_options(int argc, char** argv) {
  if (argc > kMaxArgumentCount) {
    throw std::invalid_argument("usage: program [mqtt://host:port]");
  }
  BusOptions options;
  if (argc < kMaxArgumentCount) {
    return options;
  }
  std::string_view address(argv[1]);
  if (address.substr(0, kMqttScheme.size()) == kMqttScheme) {
    address.remove_prefix(kMqttScheme.size());
  }
  const std::size_t colon = address.rfind(':');
  if (colon == std::string_view::npos) {
    options.host = std::string(address);
    return options;
  }
  options.host = std::string(address.substr(0, colon));
  options.port = parse_port(address.substr(colon + 1));
  return options;
}

void stop_on_signal(EventLoop& loop) {
  std::signal(SIGINT, request_stop);
  std::signal(SIGTERM, request_stop);
#ifdef SIGBREAK
  std::signal(SIGBREAK, request_stop);
#endif
  loop.call_every(kStopPollPeriod, [&loop] {
    if (g_is_stop_requested != 0) {
      loop.stop();
    }
  });
}

}  // namespace ondos::control_station
