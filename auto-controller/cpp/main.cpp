// Entry point for D · Auto Controller runtime (auto_controller).
#include <charconv>
#include <chrono>
#include <csignal>
#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#include "ondos/auto_controller/auto_controller_app.h"
#include "ondos/auto_controller/bus_wiring.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"

namespace {

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitBadOptions = 2;
constexpr int kMinTcpPort = 1;
constexpr int kMaxTcpPort = 65535;
constexpr auto kStopPollPeriod = std::chrono::milliseconds(50);

#ifndef ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG
#define ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG "auto-controller/cpp/config/auto_controller_config.json"
#endif

volatile std::sig_atomic_t g_stop_requested = 0;

void handle_signal(int) { g_stop_requested = 1; }

struct CliOptions {
  std::string host = std::string(ondos::constants::kBrokerHost);
  int port = ondos::constants::kBrokerTcpPort;
  std::filesystem::path models_dir =
#ifdef ONDOS_MODELS_DIR
      ONDOS_MODELS_DIR;
#else
      "auto-controller/ai/models";
#endif
  std::optional<std::filesystem::path> config_path =
      std::filesystem::path(ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG);
  bool push_resting_ball = true;
  bool rescue_stuck_ball = false;
  bool help = false;
};

void print_usage(std::ostream& out) {
  out << "Usage: auto_controller [--host HOST] [--port PORT] [--models-dir DIR] [--config FILE]\n"
      << "                       [--no-resting-ball-push] [--rescue-stuck-ball]\n"
      << "  --config FILE  variable config file (default: " ONDOS_AUTO_CONTROLLER_DEFAULT_CONFIG
      << "; pass \"\" to disable)\n"
      << "  --no-resting-ball-push  in AI mode, do not tilt further while the ball rests\n"
      << "  --rescue-stuck-ball  shake the plate when the ball has not moved for 2 s\n";
}

bool parse_port(std::string_view text, int& out_port) {
  int parsed = 0;
  const char* begin = text.data();
  const char* end = begin + text.size();
  const auto result = std::from_chars(begin, end, parsed);
  if (result.ec != std::errc{} || result.ptr != end || parsed < kMinTcpPort || parsed > kMaxTcpPort) {
    return false;
  }
  out_port = parsed;
  return true;
}

bool parse_args(int argc, char** argv, CliOptions& options, std::string& error_out) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view arg(argv[i]);
    if (arg == "--help" || arg == "-h") {
      options.help = true;
      return true;
    }
    auto require_value = [&](std::string_view flag, std::string_view& value_out) -> bool {
      if (i + 1 >= argc) {
        error_out = std::string(flag) + " requires a value";
        return false;
      }
      value_out = std::string_view(argv[++i]);
      return true;
    };
    std::string_view value;
    if (arg == "--host") {
      if (!require_value(arg, value)) return false;
      options.host = std::string(value);
    } else if (arg == "--port") {
      if (!require_value(arg, value)) return false;
      if (!parse_port(value, options.port)) {
        error_out = "invalid --port value: " + std::string(value);
        return false;
      }
    } else if (arg == "--models-dir") {
      if (!require_value(arg, value)) return false;
      options.models_dir = std::filesystem::path(value);
    } else if (arg == "--config") {
      if (!require_value(arg, value)) return false;
      if (value.empty()) {
        options.config_path.reset();
      } else {
        options.config_path = std::filesystem::path(value);
      }
    } else if (arg == "--no-resting-ball-push") {
      options.push_resting_ball = false;
    } else if (arg == "--rescue-stuck-ball") {
      options.rescue_stuck_ball = true;
    } else {
      error_out = "unknown option: " + std::string(arg);
      return false;
    }
  }
  return true;
}

}  // namespace

int main(int argc, char** argv) {
  CliOptions cli;
  std::string cli_error;
  if (!parse_args(argc, argv, cli, cli_error)) {
    std::cerr << "auto_controller: " << cli_error << '\n';
    print_usage(std::cerr);
    return kExitBadOptions;
  }
  if (cli.help) {
    print_usage(std::cout);
    return kExitOk;
  }

  std::signal(SIGINT, handle_signal);
  std::signal(SIGTERM, handle_signal);
#ifdef _WIN32
  std::signal(SIGBREAK, handle_signal);
#endif

  try {
    ondos::EventLoop loop;
    ondos::BusOptions bus_options;
    bus_options.host = cli.host;
    bus_options.port = cli.port;
    ondos::Bus bus(loop, "auto_controller", bus_options);

    ondos::auto_controller::AutoControllerApp::Options app_options;
    app_options.models_dir = cli.models_dir;
    app_options.config_path = cli.config_path;
    app_options.push_resting_ball = cli.push_resting_ball;
    app_options.rescue_stuck_ball = cli.rescue_stuck_ball;

    ondos::auto_controller::AutoControllerApp app(
        [&bus](std::string_view topic, const ondos::Json& fields) {
          bus.publish(std::string(topic), fields);
        },
        []() { return ondos::now_s(); },
        std::move(app_options));

    ondos::auto_controller::subscribe_inputs(bus, app);

    bus.connect();
    app.start();
    app.tick();

    loop.call_every(ondos::auto_controller::AutoControllerApp::kStatusPeriod,
                    [&app]() { app.tick(); });
    loop.call_every(kStopPollPeriod, [&loop]() {
      if (g_stop_requested != 0) {
        loop.stop();
      }
    });

    loop.run();
    bus.close();
    return kExitOk;
  } catch (const std::exception& exc) {
    std::cerr << "auto_controller: " << exc.what() << '\n';
    return kExitFailure;
  }
}
