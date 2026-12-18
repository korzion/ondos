// The running station (IF-03 "Launcher"): starts the broker and then the programs in the fixed start order, waits
// for each sys/online/<program>, and stops everything cleanly.
//
// A program that exits on its own is only reported: no restart and no stop of the station (#279). The retained
// topics are cleared on a clean stop only, so that GameManager can restore its game/state after a crash (#323).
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

  // Starts the broker, then every program that is not off. False if the broker did not start.
  bool start();

  // Reports programs that exit, until a stop is requested.
  void run();

  // Stops the programs in reverse start order, clears their retained topics, then stops the broker.
  void stop();

 private:
  struct RunningProgram {
    RunningProgram(std::string program_id, std::filesystem::path log_path, const Command& command);
    std::string program;
    std::filesystem::path log_file;
    ChildProcess process;
    bool is_exit_reported = false;  // also set when the launcher stops it
  };

  bool start_broker();
  void start_program(const ProgramSetting& setting);
  void wait_until_online(RunningProgram& running);
  void stop_program(RunningProgram& running);
  void clear_retained_topics();
  void report_exit(RunningProgram& running);
  void tick();
  void wait_until(const std::function<bool()>& is_done, std::chrono::milliseconds timeout);

  LauncherConfig config_;
  StationPaths paths_;
  std::filesystem::path log_folder_;
  StopRequested stop_requested_;
  std::map<std::string, std::vector<std::string>> retained_topics_;
  StationClient client_;
  std::optional<RunningProgram> broker_;
  std::deque<RunningProgram> programs_;  // in start order; a deque keeps them in place
};

}  // namespace ondos::launcher
