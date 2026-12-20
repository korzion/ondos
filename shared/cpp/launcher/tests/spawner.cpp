// Test helper for the ChildProcess and Station tests: a program that starts another program, as tsx starts
// GameManager and Electron's cli.js starts electron.exe.
//   spawner exit <program> [arguments...]                starts the program and exits at once, leaving it running
//   spawner wait <program> [arguments...]                starts the program and waits for it
//   spawner exit-after <ms> <program> [arguments...]     starts the program, exits after ms and leaves it running (a
//                                                        program that exits once what it started is online)
//   spawner kill-when <file> <program> [arguments...]    starts the program, kills it once the file exists and exits
//                                                        (a broker that goes away when the test says so)
// It prints "child <process id>" first, so that a test can check that process.
#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>
#include <string_view>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

constexpr int kExitOk = 0;
constexpr int kExitUsage = 2;
constexpr int kExitCannotStart = 3;
constexpr int kKilledExitCode = 9;
constexpr int kFirstProgramArgument = 2;            // exit, wait
constexpr int kAfterValueFirstProgramArgument = 3;  // exit-after <ms>, kill-when <file>
constexpr std::chrono::milliseconds kFilePollStep{50};

enum class Mode { Exit, Wait, ExitAfter, KillWhen };

// Where the program and its arguments start, and what exit-after and kill-when wait for.
struct Start {
  Mode mode = Mode::Exit;
  int first_program_argument = kFirstProgramArgument;
  std::chrono::milliseconds exit_after{0};
  std::filesystem::path kill_file;
};

void wait_for_file(const std::filesystem::path& file) {
  while (!std::filesystem::exists(file)) {
    std::this_thread::sleep_for(kFilePollStep);
  }
}

#ifdef _WIN32
// The arguments of the tests hold no quotes, so quoting each one is enough.
std::wstring command_line(int argc, wchar_t** argv, int first_program_argument) {
  std::wstring line;
  for (int index = first_program_argument; index < argc; ++index) {
    line += (line.empty() ? L"\"" : L" \"") + std::wstring(argv[index]) + L"\"";
  }
  return line;
}

int run(int argc, wchar_t** argv, const Start& start) {
  std::wstring line = command_line(argc, argv, start.first_program_argument);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION started{};
  if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &started)) {
    return kExitCannotStart;
  }
  std::cout << "child " << started.dwProcessId << std::endl;
  if (start.mode == Mode::Wait) {
    WaitForSingleObject(started.hProcess, INFINITE);
  }
  if (start.mode == Mode::ExitAfter) {
    std::this_thread::sleep_for(start.exit_after);
  }
  if (start.mode == Mode::KillWhen) {
    wait_for_file(start.kill_file);
    TerminateProcess(started.hProcess, kKilledExitCode);
    WaitForSingleObject(started.hProcess, INFINITE);
  }
  CloseHandle(started.hThread);
  CloseHandle(started.hProcess);
  return kExitOk;
}
#else
int run(int /*argc*/, char** argv, const Start& start) {
  const pid_t process_id = fork();
  if (process_id < 0) {
    return kExitCannotStart;
  }
  if (process_id == 0) {
    execv(argv[start.first_program_argument], argv + start.first_program_argument);
    _exit(kExitCannotStart);
  }
  std::cout << "child " << process_id << std::endl;
  if (start.mode == Mode::ExitAfter) {
    std::this_thread::sleep_for(start.exit_after);
  }
  if (start.mode == Mode::KillWhen) {
    wait_for_file(start.kill_file);
    kill(process_id, SIGKILL);
  }
  if (start.mode == Mode::Wait || start.mode == Mode::KillWhen) {
    int status = 0;
    waitpid(process_id, &status, 0);
  }
  return kExitOk;
}
#endif

int usage() {
  std::cerr << "usage: spawner exit|wait <program> [arguments...] | exit-after <ms> <program> [arguments...] | "
               "kill-when <file> <program> [arguments...]\n";
  return kExitUsage;
}

#ifdef _WIN32
std::string ascii(std::wstring_view text) {
  std::string narrow;
  for (const wchar_t letter : text) {
    narrow.push_back(static_cast<char>(letter));
  }
  return narrow;
}
#endif

// The mode is ASCII: argv[1]. The value of exit-after and kill-when is argv[2].
Start start_of(std::string_view mode, const std::filesystem::path& value) {
  Start start;
  if (mode == "wait") {
    start.mode = Mode::Wait;
  } else if (mode == "exit-after") {
    start.mode = Mode::ExitAfter;
    start.first_program_argument = kAfterValueFirstProgramArgument;
    start.exit_after = std::chrono::milliseconds(std::stoll(value.string()));
  } else if (mode == "kill-when") {
    start.mode = Mode::KillWhen;
    start.first_program_argument = kAfterValueFirstProgramArgument;
    start.kill_file = value;
  }
  return start;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  if (argc <= kFirstProgramArgument) {
    return usage();
  }
  const Start start = start_of(ascii(argv[1]), std::filesystem::path(argv[2]));
  return argc <= start.first_program_argument ? usage() : run(argc, argv, start);
}
#else
int main(int argc, char** argv) {
  if (argc <= kFirstProgramArgument) {
    return usage();
  }
  const Start start = start_of(argv[1], std::filesystem::path(argv[2]));
  return argc <= start.first_program_argument ? usage() : run(argc, argv, start);
}
#endif
