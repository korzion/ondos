// CLI executable bench_session: runs B-T1..B-T4 with the glove and receiver boards on USB and logs capture.log.
// Uses a single EventLoop with ondos::SerialPort (DTR/RTS off, #260) so both ports are drained continuously without
// locks; blocking stdin prompts run on a helper thread that posts back into the loop (CONTRIBUTING.md).
#include <asio/signal_set.hpp>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/glove_controller/bench_session.h"
#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/log_entry.h"
#include "ondos/serial_port.h"

namespace {

using ondos::EventLoop;
using ondos::MonotonicClock;
using ondos::SerialPort;
using namespace ondos::glove_controller;

struct Interrupted {};
struct SerialFailed {
  std::string message;
};

std::string read_file(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot read file: " + path.string());
  }
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return buffer.str();
}

double monotonic_seconds() {
  return std::chrono::duration<double>(MonotonicClock::now().time_since_epoch()).count();
}

class SerialBench : public Bench {
 public:
  SerialBench(EventLoop& loop, SerialPort& glove, SerialPort& receiver, const std::filesystem::path& out_file)
      : loop_(loop), receiver_(receiver), sink_(out_file, monotonic_seconds), signals_(loop.io_context(), SIGINT) {
    signals_.async_wait([this](const std::error_code& error, int /*signal_number*/) {
      if (!error) {
        interrupted_.store(true);
        loop_.stop();
      }
    });

    const auto make_rx = [this](std::string_view source) {
      return [this, source](const std::uint8_t* data, std::size_t size) {
        sink_.on_serial_bytes(source, std::string_view(reinterpret_cast<const char*>(data), size));
      };
    };
    const auto make_err = [this](std::string_view source) {
      return [this, source](const std::error_code& error) {
        const std::string detail = std::string(source) + " serial error: " + error.message();
        std::cerr << detail << std::endl;
        if (!serial_error_) {
          serial_error_ = detail;
        }
        loop_.stop();
      };
    };
    glove.start_reading(make_rx(kSourceGlove), make_err(kSourceGlove));
    receiver.start_reading(make_rx(kSourceReceiver), make_err(kSourceReceiver));
  }

  ~SerialBench() override {
    signals_.cancel();
    sink_.close();
  }

  void note(std::string_view text) override { sink_.note(text); }

  void send(std::string_view command) override {
    throw_if_stopped();
    sink_.note(command);  // before write: timestamp is not later than when the command takes effect
    std::vector<std::uint8_t> bytes;
    bytes.reserve(command.size() + 1);
    for (const char ch : command) {
      bytes.push_back(static_cast<std::uint8_t>(ch));
    }
    bytes.push_back(static_cast<std::uint8_t>('\n'));
    receiver_.write(std::move(bytes));
  }

  void wait(double seconds) override {
    throw_if_stopped();
    const auto delay = std::max(std::chrono::milliseconds{1},
                                std::chrono::duration_cast<std::chrono::milliseconds>(
                                    std::chrono::duration<double>(seconds)));
    const auto timer = loop_.call_after(delay, [this] { loop_.stop(); });
    loop_.run();
    loop_.cancel(timer);
    throw_if_stopped();
  }

  void ask(std::string_view message) override {
    throw_if_stopped();
    std::cout << "\n>>> " << message << "\n" << std::flush;
    struct PromptGuard {
      std::mutex mutex;
      bool active = true;
    };
    auto guard = std::make_shared<PromptGuard>();
    // Keep reading both serial ports on the EventLoop while waiting for Enter so a native-USB receiver never stalls.
    std::thread stdin_thread([this, guard] {
      std::string ignored;
      std::getline(std::cin, ignored);
      std::lock_guard<std::mutex> lock(guard->mutex);
      if (guard->active) {
        loop_.post([this] { loop_.stop(); });
      }
    });
    loop_.run();
    if (serial_error_ || interrupted_.load()) {
      {
        std::lock_guard<std::mutex> lock(guard->mutex);
        guard->active = false;
      }
      stdin_thread.detach();  // stdin getline may stay blocked after a serial error or Ctrl+C
      throw_if_stopped();
    }
    stdin_thread.join();
  }

  void close_log() { sink_.close(); }

  [[nodiscard]] std::size_t glove_line_count() const { return sink_.glove_line_count(); }
  [[nodiscard]] std::size_t receiver_line_count() const { return sink_.receiver_line_count(); }

 private:
  void throw_if_stopped() const {
    if (serial_error_) {
      throw SerialFailed{*serial_error_};
    }
    if (interrupted_.load()) {
      throw Interrupted{};
    }
  }

  EventLoop& loop_;
  SerialPort& receiver_;
  BenchLogSink sink_;
  asio::signal_set signals_;
  std::optional<std::string> serial_error_;
  std::atomic<bool> interrupted_{false};
};

}  // namespace

int main(int argc, char** argv) {
  try {
    std::vector<std::string> args;
    args.reserve(static_cast<std::size_t>(std::max(0, argc - 1)));
    for (int i = 1; i < argc; ++i) {
      args.emplace_back(argv[i]);
    }
    const BenchOptions options = parse_bench_options(args, std::filesystem::u8path(ONDOS_GLOVE_MODULE_DIR));
    if (options.show_help) {
      std::cout << bench_session_usage() << std::endl;
      return 0;
    }

    std::vector<bt2::HapticCase> cases;
    if (options.test_id == BenchTestId::kBt2) {
      cases = bt2::parse_cases(read_file(options.cases_file));
    }

    EventLoop loop;
    SerialPort glove(loop, options.glove_port, options.baud_rate);
    SerialPort receiver(loop, options.receiver_port, options.baud_rate);
    SerialBench bench(loop, glove, receiver, options.out_file);

    bool had_serial_error = false;
    try {
      switch (options.test_id) {
        case BenchTestId::kBt1:
          run_b_t1(bench);
          break;
        case BenchTestId::kBt2:
          run_b_t2(bench, cases);
          break;
        case BenchTestId::kBt3:
          run_b_t3(bench);
          break;
        case BenchTestId::kBt4:
          run_b_t4(bench);
          break;
      }
      bench.wait(kFinalTailWaitS);
    } catch (const Interrupted&) {
      // Ctrl+C: flush what was captured so far, matching bench_session.py.
    } catch (const SerialFailed&) {
      had_serial_error = true;
    }

    glove.close();
    receiver.close();
    bench.close_log();

    std::cout << bench.glove_line_count() << " glove lines and " << bench.receiver_line_count()
              << " receiver lines written to " << options.out_file.string() << std::endl;
    if (had_serial_error) {
      return 1;
    }
    if (options.test_id == BenchTestId::kBt1) {
      const Bt1LogPaths paths = write_b_t1_logs(options.out_file);
      std::cout << "written: " << paths.glove.string() << "\nwritten: " << paths.receiver.string() << std::endl;
    }
    return (bench.glove_line_count() > 0 && bench.receiver_line_count() > 0) ? 0 : 1;
  } catch (const std::invalid_argument& exc) {
    std::cerr << exc.what() << "\n" << bench_session_usage() << std::endl;
    return 2;
  } catch (const std::exception& exc) {
    std::cerr << "bench_session error: " << exc.what() << std::endl;
    return 1;
  }
}
