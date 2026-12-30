// CLI executable capture_serial: copies lines from one serial port to a file until the time limit or Ctrl+C.
// Opens the port with DTR and RTS off via ondos::SerialPort (#260) on a single EventLoop.
#include <asio/signal_set.hpp>

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "ondos/event_loop.h"
#include "ondos/glove_controller/capture_serial.h"
#include "ondos/serial_port.h"

int main(int argc, char** argv) {
  using namespace ondos::glove_controller;
  try {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(std::max(0, argc - 1)));
    for (int i = 1; i < argc; ++i) {
      args.emplace_back(argv[i]);
    }
    const CaptureOptions options = parse_capture_options(args);
    if (options.show_help) {
      std::cout << capture_serial_usage() << std::endl;
      return 0;
    }

    ondos::EventLoop loop;
    ondos::SerialPort port(loop, options.port, options.baud_rate);
    CaptureLogSink sink(options.out_file);
    asio::signal_set signals(loop.io_context(), SIGINT);

    signals.async_wait([&loop](const std::error_code& error, int /*signal_number*/) {
      if (!error) {
        loop.stop();
      }
    });

    bool had_serial_error = false;
    port.start_reading(
        [&sink](const std::uint8_t* data, std::size_t size) {
          sink.on_bytes(std::string_view(reinterpret_cast<const char*>(data), size));
        },
        [&loop, &had_serial_error](const std::error_code& error) {
          std::cerr << "serial error: " << error.message() << std::endl;
          had_serial_error = true;
          loop.stop();
        });

    const auto duration = std::max(std::chrono::milliseconds{1},
                                   std::chrono::duration_cast<std::chrono::milliseconds>(
                                       std::chrono::duration<double>(options.seconds)));
    const auto timer = loop.call_after(duration, [&loop] { loop.stop(); });
    loop.run();

    loop.cancel(timer);
    signals.cancel();
    port.close();
    sink.close();

    std::cout << sink.line_count() << " lines written to " << options.out_file.string() << std::endl;
    return (!had_serial_error && sink.line_count() > 0) ? 0 : 1;
  } catch (const std::invalid_argument& exc) {
    std::cerr << exc.what() << "\n" << capture_serial_usage() << std::endl;
    return 2;
  } catch (const std::exception& exc) {
    std::cerr << "capture_serial error: " << exc.what() << std::endl;
    return 1;
  }
}
