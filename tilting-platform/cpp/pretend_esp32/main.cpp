// pretend_esp32: stands in for the platform ESP32 over TCP so the bridge and A tests can run without hardware.
// DEV TOOL, not a fixture (see tilting-platform/tools/README.md).
#include <asio/io_context.hpp>
#include <asio/signal_set.hpp>
#include <csignal>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

#include "pretend_board.h"
#include "pretend_options.h"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitBadOptions = 2;

void stop_on_signals(asio::io_context& io, asio::signal_set& signals, ondos::pretend::PretendBoard& board) {
  signals.add(SIGINT);
  signals.add(SIGTERM);
#ifdef _WIN32
  signals.add(SIGBREAK);
#endif
  signals.async_wait([&io, &board](const std::error_code&, int) {
    board.stop();
    io.stop();
  });
}

}  // namespace

int main(int argc, char** argv) {
  ondos::pretend::PretendOptions options;
  try {
    options = ondos::pretend::parse_options(std::vector<std::string>(argv + 1, argv + argc));
  } catch (const std::runtime_error& error) {
    std::cerr << "pretend_esp32: " << error.what() << "\nTry --help.\n";
    return kExitBadOptions;
  }
  if (options.is_help_requested) {
    std::cout << ondos::pretend::usage_text();
    return kExitOk;
  }

  try {
    asio::io_context io;
    ondos::pretend::PretendBoard board(io, options);
    asio::signal_set signals(io);
    stop_on_signals(io, signals, board);

    std::clog << "pretend_esp32: listening on socket://127.0.0.1:" << board.local_port() << " (Ctrl+C to stop)\n";
    board.start();
    io.run();
    return kExitOk;
  } catch (const std::exception& error) {
    std::cerr << "pretend_esp32: " << error.what() << '\n';
    return kExitFailure;
  }
}
