#include "child_process.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <functional>
#include <iterator>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <signal.h>
#endif

#include "temp_folder.h"

namespace ondos::launcher {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kExitTimeout{10000};
constexpr milliseconds kPollPeriod{10};

std::optional<int> wait_for_exit(ChildProcess& process) {
  const auto deadline = std::chrono::steady_clock::now() + kExitTimeout;
  while (!process.exit_code() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(kPollPeriod);
  }
  return process.exit_code();
}

bool wait_until(const std::function<bool()>& is_done) {
  const auto deadline = std::chrono::steady_clock::now() + kExitTimeout;
  while (!is_done() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(kPollPeriod);
  }
  return is_done();
}

std::string read_file(const std::filesystem::path& file) {
  std::ifstream input(file);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

// The process id that the spawner helper prints ("child <id>").
std::optional<long> spawned_child(const std::filesystem::path& log_file) {
  std::optional<long> child;
  wait_until([&] {
    std::istringstream log(read_file(log_file));
    std::string word;
    long process_id = 0;
    if (log >> word >> process_id && word == "child") {
      child = process_id;
    }
    return child.has_value();
  });
  return child;
}

bool is_alive(long process_id) {
#ifdef _WIN32
  const HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, static_cast<DWORD>(process_id));
  if (process == nullptr) {
    return false;
  }
  const bool is_running = WaitForSingleObject(process, 0) == WAIT_TIMEOUT;
  CloseHandle(process);
  return is_running;
#else
  return ::kill(static_cast<pid_t>(process_id), 0) == 0;
#endif
}

// CTRL_BREAK reaches only processes that share the launcher's console; a test process without one cannot send it.
// The console may have no window (a hidden one), so the check asks for the processes attached to it.
bool can_request_stop() {
#ifdef _WIN32
  DWORD process_id = 0;
  return GetConsoleProcessList(&process_id, 1) != 0;
#else
  return true;
#endif
}

class ChildProcessTest : public ::testing::Test {
 protected:
  Command cmake(std::vector<std::string> arguments) const {
    arguments.insert(arguments.begin(), "-E");
    return {ONDOS_CMAKE_EXECUTABLE, arguments, folder_.path()};
  }

  // A program that starts cmake -E <arguments> and then waits for it or exits at once ("wait" or "exit").
  Command spawner(const std::string& mode, std::vector<std::string> arguments) const {
    arguments.insert(arguments.begin(), {mode, ONDOS_CMAKE_EXECUTABLE, "-E"});
    return {ONDOS_SPAWNER_EXECUTABLE, arguments, folder_.path()};
  }

  testing::TempFolder folder_;
  std::filesystem::path log_file_ = folder_.path() / "program.log";
};

TEST_F(ChildProcessTest, WritesTheProgramOutputToItsLogFile) {
  {
    ChildProcess process(cmake({"echo", "launcher-log-check"}), log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  EXPECT_NE(read_file(log_file_).find("launcher-log-check"), std::string::npos);
}

TEST_F(ChildProcessTest, EmptiesTheLogFileAtTheStart) {
  folder_.write("program.log", "old-output\n");
  {
    ChildProcess process(cmake({"echo", "new-output"}), log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  EXPECT_EQ(read_file(log_file_).find("old-output"), std::string::npos);
}

// A restart keeps what the program wrote before.
TEST_F(ChildProcessTest, WritesOnAfterTheOldOutputWhenAskedTo) {
  folder_.write("program.log", "old-output\n");
  {
    ChildProcess process(cmake({"echo", "new-output"}), log_file_, LogStart::Append);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  const std::string log = read_file(log_file_);
  EXPECT_EQ(log.find("old-output"), 0U);
  EXPECT_NE(log.find("new-output"), std::string::npos);
}

TEST_F(ChildProcessTest, ReportsTheExitCode) {
  ChildProcess process(cmake({"false"}), log_file_);
  const std::optional<int> exit_code = wait_for_exit(process);
  ASSERT_TRUE(exit_code.has_value());
  EXPECT_NE(*exit_code, 0);
}

// cmake -E cat fails if "a file.txt" arrives split at the space, as "a" and "file.txt".
TEST_F(ChildProcessTest, PassesAnArgumentWithSpacesAsOne) {
  folder_.write("a file.txt", "found-with-a-space");
  {
    ChildProcess process(cmake({"cat", "a file.txt"}), log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  EXPECT_NE(read_file(log_file_).find("found-with-a-space"), std::string::npos);
}

TEST_F(ChildProcessTest, PassesQuotesAndBackslashesUnchanged) {
  {
    ChildProcess process(cmake({"echo", "c\"d", "e\\"}), log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  EXPECT_NE(read_file(log_file_).find("c\"d e\\"), std::string::npos);
}

TEST_F(ChildProcessTest, RunsInItsWorkingFolder) {
  folder_.write("inside.txt", "found-in-working-folder");
  {
    ChildProcess process(cmake({"cat", "inside.txt"}), log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  EXPECT_NE(read_file(log_file_).find("found-in-working-folder"), std::string::npos);
}

TEST_F(ChildProcessTest, KillEndsARunningProgram) {
  ChildProcess process(cmake({"sleep", "60"}), log_file_);
  EXPECT_FALSE(process.exit_code().has_value());
  EXPECT_TRUE(process.is_running());
  process.kill();
  EXPECT_TRUE(wait_until([&] { return !process.is_running(); }));
  EXPECT_TRUE(process.exit_code().has_value());
}

TEST_F(ChildProcessTest, RequestStopEndsARunningProgram) {
  if (!can_request_stop()) {
    GTEST_SKIP() << "no console to send CTRL_BREAK on";
  }
  ChildProcess process(cmake({"sleep", "60"}), log_file_);
  process.request_stop();
  EXPECT_TRUE(wait_until([&] { return !process.is_running(); }));
}

TEST_F(ChildProcessTest, RequestStopAlsoEndsTheProcessesItStarted) {
  if (!can_request_stop()) {
    GTEST_SKIP() << "no console to send CTRL_BREAK on";
  }
  ChildProcess process(spawner("wait", {"sleep", "60"}), log_file_);
  const std::optional<long> child = spawned_child(log_file_);
  ASSERT_TRUE(child.has_value());
  process.request_stop();
  EXPECT_TRUE(wait_until([&] { return !process.is_running(); }));
  EXPECT_TRUE(wait_until([&] { return !is_alive(*child); }));
}

TEST_F(ChildProcessTest, RunsUntilWhatItStartedHasEnded) {
  ChildProcess process(spawner("exit", {"sleep", "60"}), log_file_);
  const std::optional<long> child = spawned_child(log_file_);
  ASSERT_TRUE(child.has_value());
  EXPECT_EQ(wait_for_exit(process), 0);
  EXPECT_TRUE(process.is_running());
  process.kill();
  EXPECT_TRUE(wait_until([&] { return !process.is_running(); }));
  EXPECT_TRUE(wait_until([&] { return !is_alive(*child); }));
}

TEST_F(ChildProcessTest, DestructorEndsWhatAnExitedProgramStarted) {
  std::optional<long> child;
  {
    ChildProcess process(spawner("exit", {"sleep", "60"}), log_file_);
    child = spawned_child(log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  ASSERT_TRUE(child.has_value());
  EXPECT_TRUE(wait_until([&] { return !is_alive(*child); }));
}

TEST_F(ChildProcessTest, ThrowsForAMissingExecutable) {
  const Command missing{folder_.path() / "no_such_program", {}, folder_.path()};
  EXPECT_THROW(ChildProcess process(missing, log_file_), std::runtime_error);
}

}  // namespace
}  // namespace ondos::launcher
