#include "config_change.h"

#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "program_command.h"

namespace ondos::launcher {
namespace {

using Programs = std::vector<std::string>;

LauncherConfig config_with(RunMode mode) {
  LauncherConfig config{"build/test/bin", "COM3", 0, {}};
  for (const auto program : start_order()) {
    config.programs.push_back({std::string(program), mode, {}});
  }
  return config;
}

ProgramSetting& setting_of(LauncherConfig& config, const std::string& program) {
  for (auto& setting : config.programs) {
    if (setting.program == program) {
      return setting;
    }
  }
  throw std::invalid_argument(program);
}

// The station's own commands, so that the tests check which programs really get the hardware settings.
class ConfigChangeTest : public ::testing::Test {
 protected:
  ConfigChange change(const LauncherConfig& running, const LauncherConfig& saved) const {
    return config_change(running, saved, program_commands(paths_));
  }

  StationPaths paths_{"repo", "repo/venv-python", "tools/node", "tools/mosquitto"};
};

TEST_F(ConfigChangeTest, ASerialPortChangeRestartsTheBridge) {
  for (const RunMode mode : {RunMode::Python, RunMode::Cpp}) {
    const LauncherConfig running = config_with(mode);
    LauncherConfig saved = running;
    saved.serial_port = "COM4";
    const ConfigChange result = change(running, saved);
    EXPECT_EQ(result.restarted, Programs{"bridge"}) << mode_name(mode);
    EXPECT_EQ(result.config.serial_port, "COM4");
    EXPECT_TRUE(result.next_start.empty());
  }
}

TEST_F(ConfigChangeTest, ACameraChangeRestartsVision) {
  const LauncherConfig running = config_with(RunMode::Python);
  LauncherConfig saved = running;
  saved.camera_index = 1;
  const ConfigChange result = change(running, saved);
  EXPECT_EQ(result.restarted, Programs{"vision"});
  EXPECT_EQ(result.config.camera_index, 1);
}

TEST_F(ConfigChangeTest, BothChangesRestartBothInStartOrder) {
  const LauncherConfig running = config_with(RunMode::Python);
  LauncherConfig saved = running;
  saved.serial_port = "COM4";
  saved.camera_index = 1;
  EXPECT_EQ(change(running, saved).restarted, (Programs{"bridge", "vision"}));
}

// A stub gets no --port or --camera, and a program that is off does not run: only the value is kept.
TEST_F(ConfigChangeTest, AStubOrAProgramThatIsOffIsNotRestarted) {
  LauncherConfig running = config_with(RunMode::Python);
  setting_of(running, "bridge") = {"bridge", RunMode::Stub, "auto-controller/fixtures/stand_in.py"};
  setting_of(running, "vision").mode = RunMode::Off;
  LauncherConfig saved = running;
  saved.serial_port = "COM4";
  saved.camera_index = 1;
  const ConfigChange result = change(running, saved);
  EXPECT_TRUE(result.restarted.empty());
  EXPECT_EQ(result.config.serial_port, "COM4");
  EXPECT_EQ(result.config.camera_index, 1);
}

TEST_F(ConfigChangeTest, OtherKeysWaitForTheNextStart) {
  const LauncherConfig running = config_with(RunMode::Python);
  LauncherConfig saved = running;
  saved.cpp_folder = "build/other/bin";
  setting_of(saved, "vision").mode = RunMode::Cpp;
  setting_of(saved, "game_manager") = {"game_manager", RunMode::Stub, "stand_in.py"};
  const ConfigChange result = change(running, saved);
  EXPECT_TRUE(result.restarted.empty());
  EXPECT_EQ(result.next_start, (Programs{"cpp_folder", "programs.vision", "programs.game_manager"}));
  EXPECT_EQ(result.config.cpp_folder, running.cpp_folder);
  LauncherConfig kept = result.config;
  EXPECT_EQ(setting_of(kept, "vision").mode, RunMode::Python);
}

TEST_F(ConfigChangeTest, TheSameFileChangesNothing) {
  const LauncherConfig running = config_with(RunMode::Python);
  const ConfigChange result = change(running, running);
  EXPECT_TRUE(result.restarted.empty());
  EXPECT_TRUE(result.next_start.empty());
}

}  // namespace
}  // namespace ondos::launcher
