// Unit tests of Vision's file of variable values (bus fix 3). New in the C++ version: Python had no such file.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <string>

#include "ondos/json.h"
#include "ondos/vision/variables_file.h"
#include "ondos/vision/vision_variables.h"
#include "temp_folder.h"

namespace ondos::vision::tests {
namespace {

std::filesystem::path write_file(const TempFolder& folder, const std::string& text) {
  const std::filesystem::path path = folder.path() / "vision_variables.json";
  std::ofstream(path) << text;
  return path;
}

bool contains(const std::optional<std::string>& warning, const std::string& text) {
  return warning.has_value() && warning->find(text) != std::string::npos;
}

TEST(VariablesFile, MissingFileKeepsTheValuesWithoutAWarning) {
  const TempFolder folder;
  VisionVariables variables;
  const Json before = variables.values();
  EXPECT_EQ(load_variables_file(folder.path() / "nothing.json", variables), std::nullopt);
  EXPECT_EQ(variables.values(), before);
}

TEST(VariablesFile, SavedValuesAreLoadedAgain) {
  const TempFolder folder;
  const std::filesystem::path path = folder.path() / "vision_variables.json";
  VisionVariables saved;
  saved.apply({{"lost_timeout_ms", 350}, {"edit_detection_enabled", false}, {"ball_diameter_mm", 19.5}});
  ASSERT_EQ(save_variables_file(path, saved), std::nullopt);

  VisionVariables loaded;
  EXPECT_EQ(load_variables_file(path, loaded), std::nullopt);
  EXPECT_EQ(loaded.values(), saved.values());
  EXPECT_TRUE(loaded.get("lost_timeout_ms").is_number_integer());
}

TEST(VariablesFile, SaveCreatesTheFolderAndLeavesNoTemporaryFile) {
  const TempFolder folder;
  const std::filesystem::path path = folder.path() / "station" / "vision_variables.json";
  ASSERT_EQ(save_variables_file(path, VisionVariables()), std::nullopt);
  EXPECT_TRUE(std::filesystem::is_regular_file(path));
  EXPECT_FALSE(std::filesystem::exists(folder.path() / "station" / "vision_variables.json.tmp"));
}

TEST(VariablesFile, SaveReplacesTheOldFile) {
  const TempFolder folder;
  const std::filesystem::path path = write_file(folder, R"({"vision": {"gain": 3}})");
  VisionVariables variables;
  variables.apply({{"gain", 7}});
  ASSERT_EQ(save_variables_file(path, variables), std::nullopt);
  VisionVariables loaded;
  load_variables_file(path, loaded);
  EXPECT_EQ(loaded.get("gain"), 7);
}

TEST(VariablesFile, SaveThatFailsGivesAWarning) {
  const TempFolder folder;
  const std::filesystem::path path = folder.path() / "taken";
  std::filesystem::create_directories(path / "a folder, not a file");
  EXPECT_TRUE(contains(save_variables_file(path, VisionVariables()), "cannot be saved"));
}

TEST(VariablesFile, FileThatIsNotJsonKeepsTheValues) {
  const TempFolder folder;
  VisionVariables variables;
  const Json before = variables.values();
  EXPECT_TRUE(contains(load_variables_file(write_file(folder, "{\"vision\": "), variables), "the values stay"));
  EXPECT_EQ(variables.values(), before);
}

TEST(VariablesFile, FileOfTheWrongShapeKeepsTheValues) {
  for (const char* text : {R"([1, 2])", R"({"gain": 3})", R"({"vision": [3]})"}) {
    const TempFolder folder;
    VisionVariables variables;
    const Json before = variables.values();
    EXPECT_TRUE(contains(load_variables_file(write_file(folder, text), variables), "the values stay")) << text;
    EXPECT_EQ(variables.values(), before) << text;
  }
}

TEST(VariablesFile, ValueOfTheWrongTypeKeepsEveryValue) {
  const TempFolder folder;
  VisionVariables variables;
  const Json before = variables.values();
  const auto path = write_file(folder, R"({"vision": {"gain": 3, "lost_timeout_ms": "300"}})");
  EXPECT_TRUE(contains(load_variables_file(path, variables), "lost_timeout_ms"));
  EXPECT_EQ(variables.values(), before);
}

TEST(VariablesFile, LimitedValueIsAppliedWithAWarning) {
  const TempFolder folder;
  VisionVariables variables;
  const auto path = write_file(folder, R"({"vision": {"lost_timeout_ms": 1000000, "gain": 3}})");
  EXPECT_TRUE(contains(load_variables_file(path, variables), "lost_timeout_ms limited to"));
  EXPECT_EQ(variables.get("gain"), 3);
}

TEST(VariablesFile, UnknownNameIsNamedAndTheOtherValuesAreApplied) {
  const TempFolder folder;
  VisionVariables variables;
  const auto path = write_file(folder, R"({"vision": {"camera_index": 1, "gain": 3}})");
  EXPECT_TRUE(contains(load_variables_file(path, variables), "camera_index is not a Vision variable"));
  EXPECT_EQ(variables.get("gain"), 3);
}

}  // namespace
}  // namespace ondos::vision::tests
