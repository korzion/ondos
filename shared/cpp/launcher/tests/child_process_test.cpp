#include "child_process.h"

#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <thread>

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

std::string read_file(const std::filesystem::path& file) {
  std::ifstream input(file);
  return {std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>()};
}

class ChildProcessTest : public ::testing::Test {
 protected:
  Command cmake(std::vector<std::string> arguments) const {
    arguments.insert(arguments.begin(), "-E");
    return {ONDOS_CMAKE_EXECUTABLE, arguments, folder_.path()};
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

TEST_F(ChildProcessTest, ReportsTheExitCode) {
  ChildProcess process(cmake({"false"}), log_file_);
  const std::optional<int> exit_code = wait_for_exit(process);
  ASSERT_TRUE(exit_code.has_value());
  EXPECT_NE(*exit_code, 0);
}

TEST_F(ChildProcessTest, PassesArgumentsWithSpacesAndQuotesUnchanged) {
  {
    ChildProcess process(cmake({"echo", "a b", "c\"d", "e\\"}), log_file_);
    EXPECT_EQ(wait_for_exit(process), 0);
  }
  EXPECT_NE(read_file(log_file_).find("a b c\"d e\\"), std::string::npos);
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
  process.kill();
  EXPECT_TRUE(wait_for_exit(process).has_value());
}

TEST_F(ChildProcessTest, ThrowsForAMissingExecutable) {
  const Command missing{folder_.path() / "no_such_program", {}, folder_.path()};
  EXPECT_THROW(ChildProcess process(missing, log_file_), std::runtime_error);
}

}  // namespace
}  // namespace ondos::launcher
