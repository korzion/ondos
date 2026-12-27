// The running station (IF-03 "Launcher"): starts the broker and then the programs in the fixed start order, waits
// for each sys/online/<program>, and stops everything cleanly.
//
// The app is the operator's window: when it is closed (it ends with exit code 0), the station stops. When it ends in
// any other way, the station goes on and the app is started again, unless it had only just started.
//
// Any other program that exits on its own is not restarted and the station goes on (#279). What it started is killed, and its
// retained topics are cleared (bus fix 4), except the ones that must outlive it (topics_cleared_on_exit()). If the
// broker exits, the station stops: nothing works without it. On a clean stop nothing is cleared: the station broker
// keeps no retained messages once it stops (persistence false in shared/bus/station.conf).
//
// When the configuration file is saved with a new serial_port or camera_index, the program whose command changes is
// restarted with it (#401, bus fix 6): stopped as at a station stop, its retained topics cleared with the same
// exceptions, started again in its place, and waited for. A program that had exited is started again too.
//
// The launcher waits for one thing after another, so it runs one thread that polls the broker connection, the
// programs and the configuration file instead of an EventLoop with callbacks.
#pragma once

#include <chrono>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "child_process.h"
#include "command.h"
#include "config_watcher.h"
#include "launcher_config.h"
#include "program_command.h"
#include "station_client.h"
#include "station_paths.h"

namespace ondos::launcher {

// How the station starts its broker and its programs: station_setup() for the launcher; the tests give a broker of
// their own and stand-in programs.
struct StationSetup {
  int broker_port = 0;
  Command broker;
  CommandOf program;
  std::filesystem::path interfaces_folder;  // shared/interfaces: the retained topics each program owns
};

// The station broker of shared/bus/station.conf on its fixed port, and the programs of the configuration.
StationSetup station_setup(const StationPaths& paths);

class Station {
 public:
  using StopRequested = std::function<bool()>;

  // Reads the retained topics of every program that is not off. Throws std::runtime_error if it cannot.
  Station(LauncherConfig config, StationSetup setup, ConfigWatcher watcher, std::filesystem::path log_folder,
          StopRequested stop_requested);

  // Starts the broker, then every program that is not off. False if the broker did not start or exited.
  bool start();

  // Handles programs that exit and a saved configuration, until a stop is requested or the app is closed (true), or
  // the broker exits (false).
  bool run();

  // Stops the programs in reverse start order, then the broker.
  void stop();

 private:
  struct RunningProgram {
    RunningProgram(std::string program_id, std::filesystem::path log_path);
    [[nodiscard]] bool is_running();

    std::string program;
    std::filesystem::path log_file;
    std::optional<ChildProcess> process;  // empty if it could not be started
    std::chrono::steady_clock::time_point started_at;
    bool is_exit_reported = false;        // also set when the launcher stops it
    // Exited on its own: its topics are cleared once nothing of it runs and the launcher is connected.
    bool is_clear_pending = false;
  };

  bool start_broker();
  void start_program(const ProgramSetting& setting);
  bool launch(RunningProgram& running, const ProgramSetting& setting, LogStart log_start);
  void wait_until_online(RunningProgram& running);
  void log_start_summary();
  void stop_program(RunningProgram& running);
  void check_broker();
  void handle_exit(RunningProgram& running);
  void handle_app_exit(const RunningProgram& app, int exit_code);
  void restart_failed_app();
  bool clear_topics(const std::string& program);
  void check_config();
  void restart_program(const std::string& program, const std::string& reason);
  bool clear_topics_before_restart(const std::string& program);
  [[nodiscard]] bool is_stopping() const;
  [[nodiscard]] const RunningProgram* find_running(const std::string& program) const;
  [[nodiscard]] RunningProgram* find_running(const std::string& program);
  [[nodiscard]] const ProgramSetting* find_setting(const std::string& program) const;
  void tick();
  void wait_until(const std::function<bool()>& is_done, std::chrono::milliseconds timeout);

  LauncherConfig config_;
  StationSetup setup_;
  ConfigWatcher watcher_;
  std::filesystem::path log_folder_;
  StopRequested stop_requested_;
  std::map<std::string, std::vector<std::string>> topics_cleared_on_exit_;
  StationClient client_;
  std::optional<RunningProgram> broker_;
  bool is_broker_lost_ = false;
  bool is_app_closed_ = false;
  bool is_app_restart_pending_ = false;  // the app has failed: run() starts it again
  std::deque<RunningProgram> programs_;  // every program that is not off, in start order; a deque keeps them in place
};

}  // namespace ondos::launcher
