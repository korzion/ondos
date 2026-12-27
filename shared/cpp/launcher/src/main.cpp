// The launcher (#279, IF-03 "Launcher"): starts the station broker and the programs, writes each program's output
// to its own log file in logs/, restarts the bridge or Vision when serial_port or camera_index is saved in the
// configuration file (#401), and stops everything cleanly on Ctrl+C, when the app is closed or when the broker
// exits. Start it from the repository root:
//   launcher [--config <file>]
// The configuration format is in shared/cpp/launcher/README.md.
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "config_watcher.h"
#include "launcher_config.h"
#include "launcher_log.h"
#include "program_command.h"
#include "station.h"
#include "station_paths.h"

namespace {

using ondos::launcher::log_line;

constexpr std::string_view kDefaultConfig = "shared/cpp/launcher/station.json";
constexpr std::string_view kLogFolder = "logs";
// A file that only the repository root has, at the path the station broker settings expect.
constexpr std::string_view kRepositoryMarker = "shared/bus/station.conf";
constexpr std::string_view kUsage = "usage: launcher [--config <file>]   (from the repository root)";

volatile std::sig_atomic_t g_is_stop_requested = 0;

// Set again for its signal, because Windows resets a handler after the first signal: a second Ctrl+C would
// otherwise end the launcher at once, before it has stopped its programs.
extern "C" void request_stop(int signal) {
  g_is_stop_requested = 1;
  std::signal(signal, request_stop);
}

void install_stop_handlers() {
  std::signal(SIGINT, request_stop);
  std::signal(SIGTERM, request_stop);
#ifdef SIGBREAK
  std::signal(SIGBREAK, request_stop);  // Ctrl+Break on Windows
#endif
#ifdef SIGHUP
  std::signal(SIGHUP, request_stop);  // the terminal was closed (Linux)
#endif
#ifdef SIGPIPE
  // With "launcher | tee log", Ctrl+C also ends tee: the next log line would then end the launcher before it has
  // stopped its programs.
  std::signal(SIGPIPE, SIG_IGN);
#endif
}

// The configuration file of the command line; nullopt after printing the usage.
std::optional<std::filesystem::path> config_file_of(int argc, char** argv) {
  if (argc == 1) {
    return std::filesystem::path(kDefaultConfig);
  }
  if (argc == 3 && std::string_view(argv[1]) == "--config") {
    return std::filesystem::path(argv[2]);
  }
  std::cerr << kUsage << '\n';
  return std::nullopt;
}

void print_problems(const std::vector<std::string>& problems) {
  log_line("cannot start the station:");
  for (const auto& problem : problems) {
    std::cerr << "  - " << problem << '\n';
  }
}

int run_station(const std::filesystem::path& config_file, const std::filesystem::path& repository) {
  // Before the file is read, so that a save from now on is noticed.
  ondos::launcher::ConfigWatcher watcher(config_file);
  const ondos::launcher::LauncherConfig config = ondos::launcher::load_config(config_file);
  const ondos::launcher::StationPaths paths = ondos::launcher::find_station_paths(repository);
  const std::vector<std::string> problems = ondos::launcher::start_problems(config, paths);
  if (!problems.empty()) {
    print_problems(problems);
    return EXIT_FAILURE;
  }
  const std::filesystem::path log_folder = repository / kLogFolder;
  std::filesystem::create_directories(log_folder);
  install_stop_handlers();
  ondos::launcher::Station station(config, ondos::launcher::station_setup(paths), std::move(watcher), log_folder,
                                   [] { return g_is_stop_requested != 0; });
  const bool is_ok = station.start() && station.run();
  station.stop();
  return is_ok ? EXIT_SUCCESS : EXIT_FAILURE;
}

}  // namespace

int main(int argc, char** argv) {
  const std::optional<std::filesystem::path> config_file = config_file_of(argc, argv);
  if (!config_file) {
    return EXIT_FAILURE;
  }
  const std::filesystem::path repository = std::filesystem::current_path();
  if (!std::filesystem::exists(repository / kRepositoryMarker)) {
    log_line("start the launcher from the repository root (no " + std::string(kRepositoryMarker) + " here)");
    return EXIT_FAILURE;
  }
  try {
    return run_station(*config_file, repository);
  } catch (const ondos::launcher::ConfigError& error) {
    print_problems(error.problems());
  } catch (const std::exception& error) {
    log_line(error.what());
  }
  return EXIT_FAILURE;
}
