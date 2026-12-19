// ChildProcess on Linux. Each program runs in a process group of its own, so that request_stop() and kill() reach
// every process it started and the terminal's Ctrl+C reaches only the launcher. A process that leaves the group
// (setsid, setpgid) is not followed.
#include "child_process.h"

#include <fcntl.h>
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#ifdef __linux__
#include <sys/prctl.h>
#endif

#include <cerrno>
#include <cstring>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ondos::launcher {
namespace {

constexpr int kCannotStartExitCode = 127;  // as a shell
constexpr int kSignalExitCodeBase = 128;   // as a shell: 128 + the signal number
constexpr mode_t kLogFileMode = 0644;

class UniqueFd {
 public:
  explicit UniqueFd(int fd) : fd_(fd) {}
  ~UniqueFd() {
    if (fd_ >= 0) {
      close(fd_);
    }
  }
  UniqueFd(const UniqueFd&) = delete;
  UniqueFd& operator=(const UniqueFd&) = delete;
  UniqueFd(UniqueFd&& other) noexcept : fd_(std::exchange(other.fd_, -1)) {}
  UniqueFd& operator=(UniqueFd&&) = delete;

  [[nodiscard]] int get() const { return fd_; }

 private:
  int fd_;
};

std::runtime_error system_error(const std::string& what) {
  return std::runtime_error(what + ": " + std::strerror(errno));
}

UniqueFd open_file(const std::filesystem::path& file, int flags) {
  UniqueFd fd(open(file.c_str(), flags | O_CLOEXEC, kLogFileMode));
  if (fd.get() < 0) {
    throw system_error("cannot open " + file.string());
  }
  return fd;
}

// The strings execv() needs, made before fork(): the child may only make async-signal-safe calls.
struct ExecArguments {
  explicit ExecArguments(const Command& command)
      : executable(command.executable.string()),
        working_folder(command.working_folder.string()),
        failure_message("cannot start " + executable + "\n") {
    texts.push_back(executable);
    texts.insert(texts.end(), command.arguments.begin(), command.arguments.end());
    for (auto& text : texts) {
      pointers.push_back(text.data());
    }
    pointers.push_back(nullptr);
  }

  std::string executable;
  std::string working_folder;
  std::string failure_message;
  std::vector<std::string> texts;
  std::vector<char*> pointers;
};

[[noreturn]] void run_in_child(const ExecArguments& exec, int log_fd, int no_input_fd) {
  setpgid(0, 0);
#ifdef __linux__
  prctl(PR_SET_PDEATHSIG, SIGKILL);  // ends if the launcher is killed; the processes it starts do not (header)
#endif
  dup2(no_input_fd, STDIN_FILENO);
  dup2(log_fd, STDOUT_FILENO);
  dup2(log_fd, STDERR_FILENO);
  if (chdir(exec.working_folder.c_str()) == 0) {
    execv(exec.executable.c_str(), exec.pointers.data());
  }
  [[maybe_unused]] const ssize_t written =
      write(STDERR_FILENO, exec.failure_message.data(), exec.failure_message.size());
  _exit(kCannotStartExitCode);
}

}  // namespace

struct ChildProcess::Impl {
  pid_t process_id = 0;
  std::optional<int> exit_code;
};

ChildProcess::ChildProcess(const Command& command, const std::filesystem::path& log_file, LogStart log_start)
    : impl_(std::make_unique<Impl>()) {
  if (!std::filesystem::is_regular_file(command.executable)) {
    throw std::runtime_error("cannot start " + command.executable.string() + ": no such file");
  }
  const UniqueFd log =
      open_file(log_file, O_WRONLY | O_CREAT | (log_start == LogStart::Append ? O_APPEND : O_TRUNC));
  const UniqueFd no_input = open_file("/dev/null", O_RDONLY);
  const ExecArguments exec(command);
  const pid_t process_id = fork();
  if (process_id < 0) {
    throw system_error("cannot start " + exec.executable);
  }
  if (process_id == 0) {
    run_in_child(exec, log.get(), no_input.get());
  }
  setpgid(process_id, process_id);  // also here, so that a stop right after the start reaches the group
  impl_->process_id = process_id;
}

// Kills the whole group, also when the program itself has already ended: processes it started may still run.
ChildProcess::~ChildProcess() {
  kill();
  if (exit_code()) {
    return;
  }
  int status = 0;
  waitpid(impl_->process_id, &status, 0);
}

std::optional<int> ChildProcess::exit_code() {
  int status = 0;
  if (!impl_->exit_code && waitpid(impl_->process_id, &status, WNOHANG) == impl_->process_id) {
    impl_->exit_code = WIFEXITED(status) ? WEXITSTATUS(status) : kSignalExitCodeBase + WTERMSIG(status);
  }
  return impl_->exit_code;
}

// The group exists while one of its processes runs. The program itself is reaped first, so that it does not count.
bool ChildProcess::is_running() {
  if (!exit_code()) {
    return true;
  }
  return ::kill(-impl_->process_id, 0) == 0 || errno == EPERM;
}

void ChildProcess::request_stop() { ::kill(-impl_->process_id, SIGTERM); }

void ChildProcess::kill() { ::kill(-impl_->process_id, SIGKILL); }

}  // namespace ondos::launcher
