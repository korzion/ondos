// The running station (IF-03 "Launcher"): starts the broker and then the programs in the fixed start order, waits
// for each sys/online/<program>, and stops everything cleanly.
//
// A program that exits on its own is not restarted and the station goes on (#279). What it started is killed, and its
// retained topics are cleared (bus fix 4), except the ones that must outlive it (topics_cleared_on_exit()). If the
// broker exits, the station stops: nothing works without it. On a clean stop nothing is cleared: the station broker
// keeps no retained messages once it stops (persistence false in shared/bus/station.conf).
//
// The launcher waits for one thing after another, so it runs one thread that polls the broker connection and the
// programs (tick()) instead of an EventLoop with callbacks.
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
#include "launcher_config.h"
#include "station_client.h"
#include "station_paths.h"

namespace ondos::launcher {

class Station {
 public:
  using StopRequested = std::function<bool()>;

  // Reads the retained topics of every program that is not off. Throws std::runtime_error if it cannot.
  Station(LauncherConfig config, StationPaths paths, std::filesystem::path log_folder, StopRequested stop_requested);

  // Starts the broker, then every program that is not off. False if the broker did not start or exited.
  bool start();

  // Handles programs that exit, until a stop is requested (true) or the broker exits (false).
  bool run();

  // Stops the programs in reverse start order, then the broker.
  void stop();

 private:
  struct RunningProgram {
    RunningProgram(std::string program_id, std::filesystem::path log_path, const Command& command);
    std::string program;
    std::filesystem::path log_file;
    ChildProcess process;
    bool is_exit_reported = false;  // also set when the launcher stops it
    // Exited on its own: its topics are cleared once nothing of it runs and the launcher is connected.
    bool is_clear_pending = false;
  };

  bool start_broker();
  void start_program(const ProgramSetting& setting);
  void wait_until_online(RunningProgram& running);
  void log_start_summary();
  void stop_program(RunningProgram& running);
  void check_broker();
  void handle_exit(RunningProgram& running);
  bool clear_topics_after_exit(const std::string& program);
  [[nodiscard]] bool is_stopping() const;
  [[nodiscard]] const RunningProgram* find_running(const std::string& program) const;
  void tick();
  void wait_until(const std::function<bool()>& is_done, std::chrono::milliseconds timeout);

  LauncherConfig config_;
  StationPaths paths_;
  std::filesystem::path log_folder_;
  StopRequested stop_requested_;
  std::map<std::string, std::vector<std::string>> topics_cleared_on_exit_;
  StationClient client_;
  std::optional<RunningProgram> broker_;
  bool is_broker_lost_ = false;
  std::deque<RunningProgram> programs_;  // in start order; a deque keeps them in place
};

}  // namespace ondos::launcher
