// Test helper for the ChildProcess and Station tests: a program that starts another program, as tsx starts
// GameManager and Electron's cli.js starts electron.exe.
//   spawner exit <program> [arguments...]             starts the program and exits at once, leaving it running
//   spawner wait <program> [arguments...]             starts the program and waits for it
//   spawner kill-after <ms> <program> [arguments...]  starts the program, kills it after ms and exits (a broker that
//                                                     goes away)
// It prints "child <process id>" first, so that a test can check that process.
#include <chrono>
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
constexpr int kFirstProgramArgument = 2;           // exit, wait
constexpr int kKillAfterFirstProgramArgument = 3;  // kill-after <ms>

enum class Mode { Exit, Wait, KillAfter };

// Where the program and its arguments start, and how long kill-after waits.
struct Start {
  Mode mode = Mode::Exit;
  int first_program_argument = kFirstProgramArgument;
  std::chrono::milliseconds kill_after{0};
};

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
  if (start.mode == Mode::KillAfter) {
    std::this_thread::sleep_for(start.kill_after);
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
  if (start.mode == Mode::KillAfter) {
    std::this_thread::sleep_for(start.kill_after);
    kill(process_id, SIGKILL);
  }
  if (start.mode != Mode::Exit) {
    int status = 0;
    waitpid(process_id, &status, 0);
  }
  return kExitOk;
}
#endif

int usage() {
  std::cerr << "usage: spawner exit|wait <program> [arguments...] | kill-after <ms> <program> [arguments...]\n";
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

// The mode and the time are ASCII: argv[1] and argv[2].
Start start_of(std::string_view mode, const std::string& milliseconds) {
  Start start;
  if (mode == "wait") {
    start.mode = Mode::Wait;
  } else if (mode == "kill-after") {
    start.mode = Mode::KillAfter;
    start.first_program_argument = kKillAfterFirstProgramArgument;
    start.kill_after = std::chrono::milliseconds(std::stoll(milliseconds));
  }
  return start;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  if (argc <= kFirstProgramArgument) {
    return usage();
  }
  const Start start = start_of(ascii(argv[1]), ascii(argv[2]));
  return argc <= start.first_program_argument ? usage() : run(argc, argv, start);
}
#else
int main(int argc, char** argv) {
  if (argc <= kFirstProgramArgument) {
    return usage();
  }
  const Start start = start_of(argv[1], argv[2]);
  return argc <= start.first_program_argument ? usage() : run(argc, argv, start);
}
#endif
