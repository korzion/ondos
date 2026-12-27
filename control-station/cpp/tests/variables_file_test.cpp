// GameManager's variables file: load and save (IF-07, C++ versions). Every test has a folder of its own.
#include "game_manager/variables_file.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>

#include "ondos/json.h"

namespace ondos::control_station {
namespace {

std::string read_text(const std::filesystem::path& file) {
  std::ifstream input(file);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void write_text(const std::filesystem::path& file, const std::string& text) { std::ofstream(file) << text; }

class VariablesFileTest : public ::testing::Test {
 protected:
  void SetUp() override {
    folder_ = std::filesystem::temp_directory_path() /
              ("ondos_game_manager_test_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder_);
  }

  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  [[nodiscard]] std::filesystem::path file() const { return folder_ / "game_manager_config.json"; }

  std::filesystem::path folder_;
};

GameVariables changed_values() {
  GameVariables values = default_game_variables();
  values.not_moving_time_s = 4.5;
  values.exit_hold_frames = 20;
  values.time_limit_s = 90;
  return values;
}

TEST_F(VariablesFileTest, AMissingFileGivesTheDefaultsAndIsNotCreated) {
  EXPECT_EQ(game_variables_json(load_game_variables_file(file())), game_variables_json(default_game_variables()));
  EXPECT_FALSE(std::filesystem::exists(file()));
}

TEST_F(VariablesFileTest, SavedValuesComeBackWhenLoaded) {
  save_game_variables_file(file(), changed_values());
  EXPECT_EQ(game_variables_json(load_game_variables_file(file())), game_variables_json(changed_values()));
}

TEST_F(VariablesFileTest, TheFileHasOneObjectForTheGameKey) {
  save_game_variables_file(file(), changed_values());
  const Json saved = Json::parse(read_text(file()));
  EXPECT_EQ(saved, Json({{"game", game_variables_json(changed_values())}}));
  EXPECT_EQ(saved["game"]["exit_hold_frames"].dump(), "20");  // a whole number stays one
}

TEST_F(VariablesFileTest, SavingCreatesTheFolderAndReplacesTheOldFile) {
  const std::filesystem::path deep_file = folder_ / "a" / "b" / "values.json";
  save_game_variables_file(deep_file, default_game_variables());
  save_game_variables_file(deep_file, changed_values());
  EXPECT_EQ(Json::parse(read_text(deep_file))["game"]["not_moving_time_s"], 4.5);
  EXPECT_FALSE(std::filesystem::exists(deep_file.string() + ".tmp"));  // no half file is left next to it
}

TEST_F(VariablesFileTest, ASaveThatFailsDoesNotThrow) {
  write_text(file(), "a file where the folder should be");
  EXPECT_NO_THROW(save_game_variables_file(file() / "values.json", changed_values()));
  EXPECT_FALSE(std::filesystem::exists(file() / "values.json"));
}

// The values and the log of one load.
struct Loaded {
  GameVariables values;
  std::string log;
};

Loaded load_with_log(const std::filesystem::path& file) {
  testing::internal::CaptureStdout();
  const GameVariables values = load_game_variables_file(file);
  return Loaded{values, testing::internal::GetCapturedStdout()};
}

TEST_F(VariablesFileTest, AFileThatIsNotUsableGivesTheDefaultsWithAWarning) {
  for (const std::string text : {"not json at all", "[1, 2]", R"({"game": 3})"}) {
    write_text(file(), text);
    const Loaded loaded = load_with_log(file());
    EXPECT_EQ(game_variables_json(loaded.values), game_variables_json(default_game_variables())) << text;
    EXPECT_NE(loaded.log.find("warning: variables file"), std::string::npos) << text;
  }
}

TEST_F(VariablesFileTest, AFileWithoutTheGameKeyGivesTheDefaultsWithoutAWarning) {
  write_text(file(), R"({"platform": {}})");
  const Loaded loaded = load_with_log(file());
  EXPECT_EQ(game_variables_json(loaded.values), game_variables_json(default_game_variables()));
  EXPECT_EQ(loaded.log, "");
}

// The same checks as cs/variables/game (IF-07): a value outside its limits is limited, an unknown name is left out.
TEST_F(VariablesFileTest, LoadedValuesPassTheChecksOfTheBus) {
  write_text(file(), R"({"game": {"exit_hold_frames": 1000, "not_moving_time_s": 4.5, "old_name_s": 1}})");
  const Loaded limited = load_with_log(file());
  EXPECT_DOUBLE_EQ(limited.values.exit_hold_frames, 120.0);
  EXPECT_DOUBLE_EQ(limited.values.not_moving_time_s, 4.5);
  EXPECT_NE(limited.log.find("exit_hold_frames limited to 120"), std::string::npos) << limited.log;
}

// Unlike a message, a file is not refused as a whole: the next save would write the defaults over the good values.
TEST_F(VariablesFileTest, AValueOfTheWrongTypeLosesOnlyItself) {
  write_text(file(), R"({"game": {"exit_hold_frames": 20, "not_moving_time_s": "4.5", "time_limit_s": 90,
                                  "away_hold_time_s": null}})");
  const Loaded loaded = load_with_log(file());
  GameVariables expected = default_game_variables();
  expected.exit_hold_frames = 20;
  expected.time_limit_s = 90;
  EXPECT_EQ(game_variables_json(loaded.values), game_variables_json(expected));
  EXPECT_NE(loaded.log.find("not_moving_time_s must be a number, the default stays"), std::string::npos) << loaded.log;
  EXPECT_NE(loaded.log.find("away_hold_time_s must be a number, the default stays"), std::string::npos) << loaded.log;
}

}  // namespace
}  // namespace ondos::control_station
