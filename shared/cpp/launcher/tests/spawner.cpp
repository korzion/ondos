// Test helper for the ChildProcess tests: a program that starts another program, as tsx starts GameManager and
// Electron's cli.js starts electron.exe.
//   spawner exit <program> [arguments...]   starts the program and exits at once, leaving it running
//   spawner wait <program> [arguments...]   starts the program and waits for it
// It prints "child <process id>" first, so that a test can check that process.
#include <iostream>
#include <string>
#include <string_view>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace {

constexpr int kExitOk = 0;
constexpr int kExitUsage = 2;
constexpr int kExitCannotStart = 3;
constexpr int kFirstProgramArgument = 2;

#ifdef _WIN32
// The arguments of the tests hold no quotes, so quoting each one is enough.
std::wstring command_line(int argc, wchar_t** argv) {
  std::wstring line;
  for (int index = kFirstProgramArgument; index < argc; ++index) {
    line += (line.empty() ? L"\"" : L" \"") + std::wstring(argv[index]) + L"\"";
  }
  return line;
}

int run(int argc, wchar_t** argv, bool is_waiting) {
  std::wstring line = command_line(argc, argv);
  STARTUPINFOW startup{};
  startup.cb = sizeof(startup);
  PROCESS_INFORMATION started{};
  if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &started)) {
    return kExitCannotStart;
  }
  std::cout << "child " << started.dwProcessId << std::endl;
  if (is_waiting) {
    WaitForSingleObject(started.hProcess, INFINITE);
  }
  CloseHandle(started.hThread);
  CloseHandle(started.hProcess);
  return kExitOk;
}
#else
int run(int /*argc*/, char** argv, bool is_waiting) {
  const pid_t process_id = fork();
  if (process_id < 0) {
    return kExitCannotStart;
  }
  if (process_id == 0) {
    execv(argv[kFirstProgramArgument], argv + kFirstProgramArgument);
    _exit(kExitCannotStart);
  }
  std::cout << "child " << process_id << std::endl;
  if (is_waiting) {
    int status = 0;
    waitpid(process_id, &status, 0);
  }
  return kExitOk;
}
#endif

int usage() {
  std::cerr << "usage: spawner exit|wait <program> [arguments...]\n";
  return kExitUsage;
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
  return argc <= kFirstProgramArgument ? usage() : run(argc, argv, std::wstring_view(argv[1]) == L"wait");
}
#else
int main(int argc, char** argv) {
  return argc <= kFirstProgramArgument ? usage() : run(argc, argv, std::string_view(argv[1]) == "wait");
}
#endif
