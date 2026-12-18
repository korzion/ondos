// platform_bridge: the only program on the ESP32's serial port (IF-02). It writes platform/* and glove/* on the bus and
// forwards the commands to the ESP32.
#include <asio/io_context.hpp>
#include <asio/signal_set.hpp>
#include <csignal>
#include <exception>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "bridge_options.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "platform_bridge.h"
#include "serial_port_link.h"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitBadOptions = 2;

// Ctrl+C and the launcher's stop request end the loop; the bridge then saves its values and closes the port.
void stop_loop_on_signals(ondos::EventLoop& loop, asio::signal_set& signals) {
  signals.add(SIGINT);
  signals.add(SIGTERM);
#ifdef _WIN32
  signals.add(SIGBREAK);
#endif
  signals.async_wait([&loop](const std::error_code&, int) { loop.stop(); });
}

int run(const ondos::bridge::BridgeOptions& options) {
  ondos::EventLoop loop;
  ondos::BusOptions bus_options;
  bus_options.host = options.broker_host;
  bus_options.port = options.broker_port;
  ondos::Bus bus(loop, std::string(ondos::bridge::kProgramName), bus_options);

  ondos::bridge::PlatformBridgeConfig config;
  config.port_name = options.port_name;
  config.variables_file = options.variables_file;
  config.inject_file = options.inject_file;
  ondos::bridge::PlatformBridge bridge(loop, bus, std::move(config), ondos::bridge::make_serial_port_opener(loop));
  try {
    bridge.start();
  } catch (const std::system_error& error) {
    std::cerr << "ondos bridge: " << error.what() << '\n';  // the text already names the port
    return kExitFailure;
  }
  bus.connect();

  asio::signal_set signals(loop.io_context());
  stop_loop_on_signals(loop, signals);
  loop.run();

  bridge.stop();
  bus.close();
  return kExitOk;
}

}  // namespace

int main(int argc, char** argv) {
  ondos::bridge::BridgeOptions options;
  try {
    options = ondos::bridge::parse_options(std::vector<std::string>(argv + 1, argv + argc));
  } catch (const std::runtime_error& error) {
    std::cerr << "ondos bridge: " << error.what() << "\nTry --help.\n";
    return kExitBadOptions;
  }
  if (options.is_help_requested) {
    std::cout << ondos::bridge::usage_text();
    return kExitOk;
  }
  try {
    return run(options);
  } catch (const std::exception& error) {
    std::cerr << "ondos bridge: " << error.what() << '\n';
    return kExitFailure;
  }
}
