// ChildProcess on Windows. Each program runs in a job object of its own, so that kill() also ends the processes it
// started (the .venv python.exe starts the real interpreter as a child, the Electron script starts electron.exe),
// and in a process group of its own, so that CTRL_BREAK reaches only that program and the console's Ctrl+C reaches
// only the launcher.
#include "child_process.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ondos::launcher {
namespace {

constexpr UINT kKilledExitCode = 1;

class UniqueHandle {
 public:
  explicit UniqueHandle(HANDLE handle = nullptr) : handle_(handle) {}
  ~UniqueHandle() { reset(); }
  UniqueHandle(const UniqueHandle&) = delete;
  UniqueHandle& operator=(const UniqueHandle&) = delete;
  UniqueHandle(UniqueHandle&& other) noexcept : handle_(std::exchange(other.handle_, nullptr)) {}
  UniqueHandle& operator=(UniqueHandle&& other) noexcept {
    if (this != &other) {
      reset();
      handle_ = std::exchange(other.handle_, nullptr);
    }
    return *this;
  }

  [[nodiscard]] HANDLE get() const { return handle_; }
  [[nodiscard]] bool is_valid() const { return handle_ != nullptr && handle_ != INVALID_HANDLE_VALUE; }

 private:
  void reset() {
    if (is_valid()) {
      CloseHandle(handle_);
    }
    handle_ = nullptr;
  }

  HANDLE handle_;
};

std::runtime_error windows_error(const std::string& what) {
  return std::runtime_error(what + " (Windows error " + std::to_string(GetLastError()) + ")");
}

std::wstring to_wide(const std::string& utf8) {
  if (utf8.empty()) {
    return {};
  }
  const int utf8_size = static_cast<int>(utf8.size());
  const int wide_size = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), utf8_size, nullptr, 0);
  std::wstring wide(static_cast<std::size_t>(wide_size), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, utf8.data(), utf8_size, wide.data(), wide_size);
  return wide;
}

// Quotes one argument so that the program's C runtime (CommandLineToArgvW rules) reads it back unchanged.
std::wstring quote_argument(const std::wstring& argument) {
  if (!argument.empty() && argument.find_first_of(L" \t\n\v\"") == std::wstring::npos) {
    return argument;
  }
  std::wstring quoted = L"\"";
  std::size_t backslash_count = 0;
  for (const wchar_t character : argument) {
    if (character == L'\\') {
      ++backslash_count;
      continue;
    }
    // Backslashes before a quote are doubled and the quote is escaped; elsewhere they stay as they are.
    const std::size_t escaped_count = character == L'"' ? backslash_count * 2 + 1 : backslash_count;
    quoted.append(escaped_count, L'\\');
    quoted.push_back(character);
    backslash_count = 0;
  }
  quoted.append(backslash_count * 2, L'\\');  // before the closing quote
  quoted.push_back(L'"');
  return quoted;
}

std::wstring command_line(const Command& command) {
  std::wstring line = quote_argument(command.executable.wstring());
  for (const auto& argument : command.arguments) {
    line += L' ';
    line += quote_argument(to_wide(argument));
  }
  return line;
}

UniqueHandle open_inheritable(const std::filesystem::path& file, DWORD access, DWORD creation) {
  SECURITY_ATTRIBUTES inheritable{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
  UniqueHandle handle(CreateFileW(file.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable, creation,
                                  FILE_ATTRIBUTE_NORMAL, nullptr));
  if (!handle.is_valid()) {
    throw windows_error("cannot open " + file.string());
  }
  return handle;
}

UniqueHandle create_kill_on_close_job() {
  UniqueHandle job(CreateJobObjectW(nullptr, nullptr));
  if (!job.is_valid()) {
    throw windows_error("cannot create a job object");
  }
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
  if (!SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits, sizeof(limits))) {
    throw windows_error("cannot set up a job object");
  }
  return job;
}

// The program inherits only these handles, not every inheritable handle of the launcher (its broker socket).
class InheritedHandles {
 public:
  explicit InheritedHandles(std::vector<HANDLE> handles) : handles_(std::move(handles)) {
    SIZE_T size = 0;
    InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
    buffer_.resize(size);
    list_ = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer_.data());
    if (!InitializeProcThreadAttributeList(list_, 1, 0, &size)) {
      throw windows_error("cannot prepare the inherited handles");
    }
    if (!UpdateProcThreadAttribute(list_, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles_.data(),
                                   handles_.size() * sizeof(HANDLE), nullptr, nullptr)) {
      DeleteProcThreadAttributeList(list_);
      throw windows_error("cannot prepare the inherited handles");
    }
  }
  ~InheritedHandles() { DeleteProcThreadAttributeList(list_); }
  InheritedHandles(const InheritedHandles&) = delete;
  InheritedHandles& operator=(const InheritedHandles&) = delete;
  InheritedHandles(InheritedHandles&&) = delete;
  InheritedHandles& operator=(InheritedHandles&&) = delete;

  [[nodiscard]] LPPROC_THREAD_ATTRIBUTE_LIST get() const { return list_; }

 private:
  std::vector<HANDLE> handles_;
  std::vector<char> buffer_;
  LPPROC_THREAD_ATTRIBUTE_LIST list_ = nullptr;
};

}  // namespace

struct ChildProcess::Impl {
  UniqueHandle job;
  UniqueHandle process;
  DWORD process_id = 0;
  std::optional<int> exit_code;
};

ChildProcess::ChildProcess(const Command& command, const std::filesystem::path& log_file, LogStart log_start)
    : impl_(std::make_unique<Impl>()) {
  impl_->job = create_kill_on_close_job();
  // FILE_APPEND_DATA without write access: every write goes to the end of the file.
  const UniqueHandle log = log_start == LogStart::Append
                               ? open_inheritable(log_file, FILE_APPEND_DATA | SYNCHRONIZE, OPEN_ALWAYS)
                               : open_inheritable(log_file, GENERIC_WRITE, CREATE_ALWAYS);
  const UniqueHandle no_input = open_inheritable(L"NUL", GENERIC_READ, OPEN_EXISTING);
  const InheritedHandles inherited({log.get(), no_input.get()});

  STARTUPINFOEXW startup{};
  startup.StartupInfo.cb = sizeof(startup);
  startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  startup.StartupInfo.hStdInput = no_input.get();
  startup.StartupInfo.hStdOutput = log.get();
  startup.StartupInfo.hStdError = log.get();
  startup.lpAttributeList = inherited.get();

  std::wstring line = command_line(command);
  // Suspended until it is in the job, so that every process it starts is in the job too.
  const DWORD flags = CREATE_NEW_PROCESS_GROUP | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT;
  PROCESS_INFORMATION started{};
  if (!CreateProcessW(command.executable.c_str(), line.data(), nullptr, nullptr, TRUE, flags, nullptr,
                      command.working_folder.c_str(), &startup.StartupInfo, &started)) {
    throw windows_error("cannot start " + command.executable.string());
  }
  const UniqueHandle thread(started.hThread);
  impl_->process = UniqueHandle(started.hProcess);
  impl_->process_id = started.dwProcessId;
  if (!AssignProcessToJobObject(impl_->job.get(), impl_->process.get())) {
    TerminateProcess(impl_->process.get(), kKilledExitCode);
    throw windows_error("cannot put " + command.executable.string() + " in its job object");
  }
  ResumeThread(thread.get());
}

// Closing the job ends every process in it that still runs (KILL_ON_JOB_CLOSE).
ChildProcess::~ChildProcess() = default;

std::optional<int> ChildProcess::exit_code() {
  if (!impl_->exit_code && WaitForSingleObject(impl_->process.get(), 0) == WAIT_OBJECT_0) {
    DWORD code = 0;
    GetExitCodeProcess(impl_->process.get(), &code);
    impl_->exit_code = static_cast<int>(code);
  }
  return impl_->exit_code;
}

// The program itself is checked first: the job counts it as gone a moment before its exit code can be read.
bool ChildProcess::is_running() {
  if (!exit_code()) {
    return true;
  }
  JOBOBJECT_BASIC_ACCOUNTING_INFORMATION accounting{};
  if (!QueryInformationJobObject(impl_->job.get(), JobObjectBasicAccountingInformation, &accounting,
                                 sizeof(accounting), nullptr)) {
    return false;
  }
  return accounting.ActiveProcesses > 0;
}

void ChildProcess::request_stop() { GenerateConsoleCtrlEvent(CTRL_BREAK_EVENT, impl_->process_id); }

void ChildProcess::kill() { TerminateJobObject(impl_->job.get(), kKilledExitCode); }

}  // namespace ondos::launcher
