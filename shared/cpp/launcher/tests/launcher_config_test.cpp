#include "launcher_config.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <string>

#include "ondos/json.h"
#include "ondos/topic_info.h"
#include "temp_folder.h"

namespace ondos::launcher {
namespace {

Json valid_config() {
  Json programs = Json::object();
  for (const auto program : start_order()) {
    programs[std::string(program)] = {{"mode", "python"}};
  }
  return {{"cpp_folder", "build/test/bin"}, {"serial_port", "COM9"}, {"camera_index", 2}, {"programs", programs}};
}

class LauncherConfigTest : public ::testing::Test {
 protected:
  std::filesystem::path write(const Json& config) { return folder_.write("station.json", config.dump()); }

  // The problems of a file that load_config() refuses.
  std::vector<std::string> problems_of(const Json& config) {
    try {
      load_config(write(config));
    } catch (const ConfigError& error) {
      return error.problems();
    }
    ADD_FAILURE() << "load_config accepted the file";
    return {};
  }

  testing::TempFolder folder_;
};

bool has_problem_with(const std::vector<std::string>& problems, const std::string& text) {
  return std::any_of(problems.begin(), problems.end(),
                     [&](const std::string& problem) { return problem.find(text) != std::string::npos; });
}

TEST(StartOrder, HoldsEveryRuntimeProgramOnce) {
  const auto& order = start_order();
  EXPECT_EQ(order.size(), 7U);
  for (const auto program : order) {
    EXPECT_TRUE(is_program_id(program)) << program;
    EXPECT_EQ(std::count(order.begin(), order.end(), program), 1) << program;
  }
}

TEST(StartOrder, StartsTheRecorderBeforeTheApp) {
  const auto& order = start_order();
  EXPECT_LT(std::find(order.begin(), order.end(), "recorder"), std::find(order.begin(), order.end(), "cs_app"));
}

TEST_F(LauncherConfigTest, ReadsEveryProgramInTheStartOrder) {
  Json config = valid_config();
  config["programs"]["vision"]["mode"] = "cpp";
  config["programs"]["replay"]["mode"] = "off";
  const LauncherConfig loaded = load_config(write(config));
  ASSERT_EQ(loaded.programs.size(), start_order().size());
  for (std::size_t index = 0; index < loaded.programs.size(); ++index) {
    EXPECT_EQ(loaded.programs[index].program, start_order()[index]);
  }
  EXPECT_EQ(loaded.programs[1].mode, RunMode::Cpp);
  EXPECT_EQ(loaded.programs.back().mode, RunMode::Off);
}

TEST_F(LauncherConfigTest, ReadsTheHardwareSettingsAndTheCppFolder) {
  const LauncherConfig loaded = load_config(write(valid_config()));
  EXPECT_EQ(loaded.serial_port, "COM9");
  EXPECT_EQ(loaded.camera_index, 2);
  EXPECT_EQ(loaded.cpp_folder, std::filesystem::path("build/test/bin"));
}

TEST_F(LauncherConfigTest, ReadsTheScriptOfAStub) {
  Json config = valid_config();
  config["programs"]["bridge"] = {{"mode", "stub"}, {"stub_script", "tilting-platform/fixtures/stand_in.py"}};
  const LauncherConfig loaded = load_config(write(config));
  EXPECT_EQ(loaded.programs.front().mode, RunMode::Stub);
  EXPECT_EQ(loaded.programs.front().stub_script, std::filesystem::path("tilting-platform/fixtures/stand_in.py"));
}

TEST_F(LauncherConfigTest, NamesAnUnknownMode) {
  Json config = valid_config();
  config["programs"]["vision"]["mode"] = "rust";
  EXPECT_TRUE(has_problem_with(problems_of(config), "programs.vision.mode \"rust\" is unknown"));
}

TEST_F(LauncherConfigTest, NamesAMissingProgram) {
  Json config = valid_config();
  config["programs"].erase("recorder");
  EXPECT_TRUE(has_problem_with(problems_of(config), "programs.recorder is missing"));
}

TEST_F(LauncherConfigTest, NamesAnUnknownProgram) {
  Json config = valid_config();
  config["programs"]["launcher"] = {{"mode", "cpp"}};
  EXPECT_TRUE(has_problem_with(problems_of(config), "programs.launcher is not a program"));
}

TEST_F(LauncherConfigTest, StubModeNeedsAScript) {
  Json config = valid_config();
  config["programs"]["bridge"] = {{"mode", "stub"}};
  EXPECT_TRUE(has_problem_with(problems_of(config), "stub mode needs \"stub_script\""));
}

TEST_F(LauncherConfigTest, CameraIndexIsZeroOrMore) {
  Json config = valid_config();
  config["camera_index"] = -1;
  EXPECT_TRUE(has_problem_with(problems_of(config), "camera_index"));
}

TEST_F(LauncherConfigTest, CameraIndexFitsAnInt) {
  Json config = valid_config();
  config["camera_index"] = 4294967296ULL;  // 2^32: get<int>() would make it 0
  EXPECT_TRUE(has_problem_with(problems_of(config), "camera_index"));
  config["camera_index"] = 2147483647;
  EXPECT_EQ(load_config(write(config)).camera_index, 2147483647);
}

TEST_F(LauncherConfigTest, SerialPortIsNotEmpty) {
  Json config = valid_config();
  config["serial_port"] = "";
  EXPECT_TRUE(has_problem_with(problems_of(config), "\"serial_port\" is empty"));
}

TEST_F(LauncherConfigTest, CppFolderIsNotEmpty) {
  Json config = valid_config();
  config["cpp_folder"] = "";
  EXPECT_TRUE(has_problem_with(problems_of(config), "\"cpp_folder\" is empty"));
}

TEST_F(LauncherConfigTest, ListsEveryProblemAtOnce) {
  Json config = valid_config();
  config.erase("serial_port");
  config["programs"]["vision"]["mode"] = "rust";
  const std::vector<std::string> problems = problems_of(config);
  EXPECT_TRUE(has_problem_with(problems, "serial_port"));
  EXPECT_TRUE(has_problem_with(problems, "programs.vision.mode"));
}

TEST_F(LauncherConfigTest, NamesAFileThatIsNotJson) {
  const std::filesystem::path file = folder_.write("station.json", "{ \"programs\": ");
  try {
    load_config(file);
    FAIL() << "load_config accepted the file";
  } catch (const ConfigError& error) {
    EXPECT_TRUE(has_problem_with(error.problems(), "is not a JSON object"));
  }
}

TEST_F(LauncherConfigTest, NamesAMissingFile) {
  try {
    load_config(folder_.path() / "no_such_file.json");
    FAIL() << "load_config accepted a missing file";
  } catch (const ConfigError& error) {
    EXPECT_TRUE(has_problem_with(error.problems(), "cannot open"));
  }
}

TEST(LauncherConfigDefault, TheShippedFileLoads) {
  const std::filesystem::path shipped = std::filesystem::path(ONDOS_INTERFACES_DIR) / "../cpp/launcher/station.json";
  EXPECT_NO_THROW(load_config(shipped));
}

}  // namespace
}  // namespace ondos::launcher
