#include "program_command.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "temp_folder.h"

namespace ondos::launcher {
namespace {

StationPaths paths_in(const std::filesystem::path& repository) {
  return {repository, repository / "venv-python", repository / "tools/node", repository / "tools/mosquitto"};
}

LauncherConfig config_with(RunMode mode) {
  LauncherConfig config{"build/test/bin", "COM9", 2, {}};
  for (const auto program : start_order()) {
    config.programs.push_back({std::string(program), mode, {}});
  }
  return config;
}

const ProgramSetting& setting_of(const LauncherConfig& config, const std::string& program) {
  return *std::find_if(config.programs.begin(), config.programs.end(),
                       [&](const ProgramSetting& setting) { return setting.program == program; });
}

bool contains(const std::vector<std::string>& texts, const std::string& part) {
  return std::any_of(texts.begin(), texts.end(),
                     [&](const std::string& text) { return text.find(part) != std::string::npos; });
}

class ProgramCommandTest : public ::testing::Test {
 protected:
  testing::TempFolder folder_;
  StationPaths paths_ = paths_in(folder_.path());
};

TEST_F(ProgramCommandTest, PythonBridgeRunsTheBridgePackageWithTheSerialPort) {
  const LauncherConfig config = config_with(RunMode::Python);
  const Command command = program_command(setting_of(config, "bridge"), config, paths_).command;
  EXPECT_EQ(command.executable, paths_.python);
  EXPECT_EQ(command.arguments, (std::vector<std::string>{"-u", "-m", "bridge", "--port", "COM9"}));
  EXPECT_EQ(command.working_folder, folder_.path() / "tilting-platform");
}

TEST_F(ProgramCommandTest, PythonVisionGetsTheCameraIndex) {
  const LauncherConfig config = config_with(RunMode::Python);
  const Command command = program_command(setting_of(config, "vision"), config, paths_).command;
  EXPECT_EQ(command.arguments, (std::vector<std::string>{"-u", "-m", "vision", "--camera", "2"}));
  EXPECT_EQ(command.working_folder, folder_.path());
}

TEST_F(ProgramCommandTest, CppVisionGetsTheCameraIndexAndTheFileOfItsVariables) {
  const LauncherConfig config = config_with(RunMode::Cpp);
  const Command command = program_command(setting_of(config, "vision"), config, paths_).command;
  EXPECT_EQ(command.executable, folder_.path() / "build/test/bin" / executable_file_name("vision"));
  EXPECT_EQ(command.arguments, (std::vector<std::string>{"--camera", "2", "--variables-file",
                                                         "vision/cpp/config/vision_variables.json"}));
  EXPECT_EQ(command.working_folder, folder_.path());  // the variables file is relative to it
}

TEST_F(ProgramCommandTest, TypeScriptProgramsRunWithNodeAndTsx) {
  const LauncherConfig config = config_with(RunMode::Python);
  const Command command = program_command(setting_of(config, "game_manager"), config, paths_).command;
  EXPECT_EQ(command.executable, paths_.node);
  ASSERT_EQ(command.arguments.size(), 2U);
  EXPECT_EQ(std::filesystem::path(command.arguments[0]).filename(), "cli.mjs");
  EXPECT_EQ(command.arguments[1], "game-manager/main.ts");
  EXPECT_EQ(command.working_folder, folder_.path() / "control-station");
}

TEST_F(ProgramCommandTest, TheCppBridgeIsThePlatformBridgeWithTheSameHardwareSettings) {
  const LauncherConfig config = config_with(RunMode::Cpp);
  const Command command = program_command(setting_of(config, "bridge"), config, paths_).command;
  EXPECT_EQ(command.executable, folder_.path() / "build/test/bin" / executable_file_name("platform_bridge"));
  EXPECT_EQ(command.arguments, (std::vector<std::string>{"--port", "COM9"}));
  EXPECT_EQ(command.working_folder, folder_.path() / "tilting-platform");
}

TEST_F(ProgramCommandTest, TheCppRecorderAndReplayUseTheSameRecordingsFolder) {
  const LauncherConfig config = config_with(RunMode::Cpp);
  for (const char* program : {"recorder", "replay"}) {
    const Command command = program_command(setting_of(config, program), config, paths_).command;
    EXPECT_EQ(command.executable, folder_.path() / "build/test/bin" / executable_file_name(program));
    EXPECT_EQ(command.working_folder, folder_.path() / "control-station");
    EXPECT_TRUE(command.arguments.empty());  // replay without arguments is the listen mode
  }
}

TEST_F(ProgramCommandTest, CppGameManagerGetsNoArgumentsAndUsesTheStationBroker) {
  const LauncherConfig config = config_with(RunMode::Cpp);
  const Command command = program_command(setting_of(config, "game_manager"), config, paths_).command;
  EXPECT_EQ(command.executable, folder_.path() / "build/test/bin" / executable_file_name("game_manager"));
  EXPECT_TRUE(command.arguments.empty());
}

TEST_F(ProgramCommandTest, AStubRunsItsScriptWithPythonFromTheRepositoryRoot) {
  LauncherConfig config = config_with(RunMode::Off);
  config.programs.front() = {"bridge", RunMode::Stub, "fixtures/stand_in.py"};
  const Command command = program_command(config.programs.front(), config, paths_).command;
  EXPECT_EQ(command.executable, paths_.python);
  EXPECT_EQ(command.arguments, (std::vector<std::string>{"-u", "fixtures/stand_in.py"}));
  EXPECT_EQ(command.working_folder, folder_.path());
}

TEST_F(ProgramCommandTest, EveryProgramHasAPythonAndACppCommand) {
  for (const RunMode mode : {RunMode::Python, RunMode::Cpp}) {
    const LauncherConfig config = config_with(mode);
    for (const auto& setting : config.programs) {
      EXPECT_NO_THROW(program_command(setting, config, paths_)) << setting.program;
    }
  }
}

TEST_F(ProgramCommandTest, TheBrokerRunsWithTheStationSettingsFromTheRepositoryRoot) {
  const Command command = broker_command(paths_).command;
  EXPECT_EQ(command.executable, paths_.mosquitto);
  EXPECT_EQ(command.arguments, (std::vector<std::string>{"-c", "shared/bus/station.conf"}));
  EXPECT_EQ(command.working_folder, folder_.path());
}

TEST_F(ProgramCommandTest, NamesEveryMissingFileWithItsFix) {
  const std::vector<std::string> problems = start_problems(config_with(RunMode::Python), paths_);
  EXPECT_TRUE(contains(problems, "broker: "));
  EXPECT_TRUE(contains(problems, "install Mosquitto"));
  EXPECT_TRUE(contains(problems, "bridge: "));
  EXPECT_TRUE(contains(problems, "create the virtual environment .venv"));
  EXPECT_TRUE(contains(problems, "npm run build"));
}

TEST_F(ProgramCommandTest, NamesAToolThatWasNotFound) {
  StationPaths no_node = paths_;
  no_node.node.clear();
  const std::vector<std::string> problems = start_problems(config_with(RunMode::Python), no_node);
  EXPECT_TRUE(contains(problems, "recorder: install Node.js"));
}

TEST_F(ProgramCommandTest, NoProblemsWhenEveryFileIsThere) {
  const LauncherConfig config = config_with(RunMode::Python);
  std::vector<std::filesystem::path> required = {};
  for (const auto& file : broker_command(paths_).required_files) {
    required.push_back(std::filesystem::relative(file.path, folder_.path()));
  }
  for (const auto& setting : config.programs) {
    for (const auto& file : program_command(setting, config, paths_).required_files) {
      required.push_back(std::filesystem::relative(file.path, folder_.path()));
    }
  }
  // Longest first: a required folder (node_modules) is then made as the parent of the files inside it.
  std::sort(required.begin(), required.end(), [](const auto& left, const auto& right) {
    return left.string().size() > right.string().size();
  });
  for (const auto& file : required) {
    if (!std::filesystem::exists(folder_.path() / file)) {
      folder_.write(file, "");
    }
  }
  EXPECT_EQ(start_problems(config, paths_), std::vector<std::string>{});
}

TEST_F(ProgramCommandTest, ProgramsThatAreOffNeedNothing) {
  const std::vector<std::string> problems = start_problems(config_with(RunMode::Off), paths_);
  EXPECT_FALSE(contains(problems, "bridge: "));
  EXPECT_TRUE(contains(problems, "broker: "));
}

}  // namespace
}  // namespace ondos::launcher
