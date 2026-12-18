// One program started by the launcher, with its output (stdout and stderr) in its own log file and no input.
// The program and every process it starts end with the launcher: on Windows through a job object
// (KILL_ON_JOB_CLOSE), on Linux through PR_SET_PDEATHSIG.
#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include "command.h"

namespace ondos::launcher {

class ChildProcess {
 public:
  // Starts the command; the log file is created or emptied. Throws std::runtime_error if it cannot start.
  ChildProcess(const Command& command, const std::filesystem::path& log_file);
  // Kills the program if it still runs.
  ~ChildProcess();
  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;
  ChildProcess(ChildProcess&&) = delete;
  ChildProcess& operator=(ChildProcess&&) = delete;

  // The exit code once the program has ended; checks without waiting.
  std::optional<int> exit_code();

  // Asks the program to end: SIGTERM on Linux, CTRL_BREAK on Windows, to its own process group.
  void request_stop();

  // Ends the program and every process it started.
  void kill();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ondos::launcher
