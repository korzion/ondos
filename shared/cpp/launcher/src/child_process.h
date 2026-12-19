// One program started by the launcher, with its output (stdout and stderr) in its own log file and no input.
//
// The program and the processes it starts run together: in a job object of their own on Windows, in a process group
// of their own on Linux. A stop or a kill reaches all of them, and the program counts as running until the last one
// has ended.
//
// When the launcher itself ends: on Windows the job ends every process in it (KILL_ON_JOB_CLOSE), also if the
// launcher crashes or is killed. On Linux the destructor kills the group when the launcher ends normally, but if the
// launcher is killed (SIGKILL) or crashes, only the program itself ends (PR_SET_PDEATHSIG); the processes it started
// (for example the ones tsx and Electron start) can stay.
#pragma once

#include <filesystem>
#include <memory>
#include <optional>

#include "command.h"

namespace ondos::launcher {

// Whether a program's log file is emptied when the program starts, or kept and written on (a restart).
enum class LogStart { Empty, Append };

class ChildProcess {
 public:
  // Starts the command; the log file is created, and emptied unless log_start says Append. Throws
  // std::runtime_error if it cannot start.
  ChildProcess(const Command& command, const std::filesystem::path& log_file, LogStart log_start = LogStart::Empty);
  // Kills the program and every process it started that still runs.
  ~ChildProcess();
  ChildProcess(const ChildProcess&) = delete;
  ChildProcess& operator=(const ChildProcess&) = delete;
  ChildProcess(ChildProcess&&) = delete;
  ChildProcess& operator=(ChildProcess&&) = delete;

  // The program's exit code once the program itself has ended, even if processes it started still run. Checks
  // without waiting.
  std::optional<int> exit_code();

  // The program or a process it started still runs. Checks without waiting.
  bool is_running();

  // Asks the program and the processes it started to end: SIGTERM on Linux, CTRL_BREAK on Windows, to its own
  // process group.
  void request_stop();

  // Ends the program and every process it started.
  void kill();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ondos::launcher
