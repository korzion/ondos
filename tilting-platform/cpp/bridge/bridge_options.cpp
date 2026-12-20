#include "bridge_options.h"

#include <charconv>
#include <stdexcept>
#include <system_error>

#include "ondos/generated/topics.h"

#ifndef ONDOS_BRIDGE_DEFAULT_CONFIG
#error "ONDOS_BRIDGE_DEFAULT_CONFIG is set by CMake: <source>/tilting-platform/cpp/config/bridge_config.json"
#endif

namespace ondos::bridge {
namespace {

constexpr int kMaxTcpPort = 65535;

std::string value_after(const std::vector<std::string>& args, std::size_t option_index) {
  if (option_index + 1 >= args.size()) {
    throw std::runtime_error("option " + args[option_index] + " needs a value");
  }
  return args[option_index + 1];
}

int read_tcp_port(const std::string& option, const std::string& text) {
  int port = 0;
  const char* end = text.data() + text.size();
  const auto result = std::from_chars(text.data(), end, port);
  if (result.ec != std::errc() || result.ptr != end || port < 1 || port > kMaxTcpPort) {
    throw std::runtime_error("option " + option + " needs a port number from 1 to 65535, not \"" + text + "\"");
  }
  return port;
}

}  // namespace

BridgeOptions parse_options(const std::vector<std::string>& args) {
  BridgeOptions options;
  options.variables_file = std::filesystem::u8path(ONDOS_BRIDGE_DEFAULT_CONFIG);
  for (std::size_t i = 0; i < args.size(); ++i) {
    const std::string& option = args[i];
    if (option == "--help") {
      options.is_help_requested = true;
      continue;
    }
    if (option == "--port") {
      options.port_name = value_after(args, i++);
    } else if (option == "--config") {
      options.variables_file = std::filesystem::path(value_after(args, i++));  // argv is in the ANSI code page
    } else if (option == "--broker-host") {
      options.broker_host = value_after(args, i++);
    } else if (option == "--broker-port") {
      options.broker_port = read_tcp_port(option, value_after(args, i++));
    } else if (option == "--inject") {
      options.inject_file = std::filesystem::path(value_after(args, i++));
    } else {
      throw std::runtime_error("unknown option " + option);
    }
  }
  if (options.port_name.empty() && !options.is_help_requested) {
    throw std::runtime_error("option --port is required (the serial port of the ESP32, e.g. COM5 or /dev/ttyUSB0)");
  }
  return options;
}

std::string usage_text() {
  return "Usage: platform_bridge --port NAME [options]\n"
         "  --port NAME         serial port of the ESP32, e.g. COM5 or /dev/ttyUSB0 (required)\n"
         "  --config FILE       file of the variable values (default: " ONDOS_BRIDGE_DEFAULT_CONFIG ")\n"
         "  --broker-host HOST  MQTT broker address (default: " + std::string(constants::kBrokerHost) + ")\n"
         "  --broker-port PORT  MQTT broker TCP port (default: " + std::to_string(constants::kBrokerTcpPort) + ")\n"
         "  --inject FILE       test A-T2 only: glove_data.json to play into the ESP32 as InjectGloveData\n"
         "  --help              this text\n";
}

}  // namespace ondos::bridge
