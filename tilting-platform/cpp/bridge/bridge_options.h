// The command line of platform_bridge.
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ondos::bridge {

struct BridgeOptions {
  std::string port_name;                              // --port, required: serial_port is in the launcher configuration
  std::filesystem::path variables_file;               // --config: where the bridge keeps its variable values
  std::string broker_host;                            // --broker-host; empty = the station broker host
  int broker_port = 0;                                // --broker-port; 0 = the station broker port
  std::optional<std::filesystem::path> inject_file;   // --inject, test A-T2 only
  bool is_help_requested = false;                     // --help
};

// The arguments after the program name. Throws std::runtime_error, with a text for the user, for an unknown option, an
// option without its value, a bad port number or a missing --port (unless --help is given).
BridgeOptions parse_options(const std::vector<std::string>& args);

std::string usage_text();

// Option-parsing helpers shared with pretend_esp32.
std::string value_after(const std::vector<std::string>& args, std::size_t option_index);
int read_tcp_port(const std::string& option, const std::string& text);

}  // namespace ondos::bridge
