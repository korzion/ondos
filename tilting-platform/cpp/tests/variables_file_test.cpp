// The variables file: load, save, the delayed save of the bridge and the round trip through a new bridge. Every test
// has a folder of its own.
#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include "bridge_fixture.h"
#include "variables_file.h"

namespace ondos::bridge {
namespace {

using std::chrono::milliseconds;

std::string read_text(const std::filesystem::path& file) {
  std::ifstream input(file);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

void write_text(const std::filesystem::path& file, const std::string& text) { std::ofstream(file) << text; }

Json read_json(const std::filesystem::path& file) { return Json::parse(read_text(file)); }

class VariablesFileTest : public PlatformBridgeTest {
 protected:
  std::filesystem::path file() const { return folder_.path() / "bridge_config.json"; }

  Variables loaded() {
    Variables variables;
    load_variables_file(file(), variables);
    return variables;
  }
};

TEST_F(VariablesFileTest, AMissingFileLeavesTheDefaults) {
  EXPECT_EQ(loaded().to_json(), Variables().to_json());
}

TEST_F(VariablesFileTest, SavedValuesComeBackWhenLoaded) {
  Variables variables;
  variables.update(kPlatformKey, {{"max_tilt_deg", 7.5}, {"glove_gain", 2.0}});
  variables.update(kGloveKey, {{"is_vibration_enabled", false}, {"vibration_intensity_pct", 30}});
  save_variables_file(file(), variables);
  EXPECT_EQ(loaded().to_json(), variables.to_json());
}

TEST_F(VariablesFileTest, TheFileIsTheJsonOfTheVariables) {
  Variables variables;
  save_variables_file(file(), variables);
  EXPECT_EQ(read_json(file()), variables.to_json());
}

TEST_F(VariablesFileTest, SavingCreatesTheFolderAndReplacesTheOldFile) {
  const std::filesystem::path deep_file = folder_.path() / "a" / "b" / "values.json";
  Variables variables;
  save_variables_file(deep_file, variables);
  variables.update(kPlatformKey, {{"max_tilt_deg", 3.0}});
  save_variables_file(deep_file, variables);
  EXPECT_EQ(read_json(deep_file)["platform"]["max_tilt_deg"], 3.0);
  EXPECT_FALSE(std::filesystem::exists(deep_file.string() + ".tmp"));  // no half file is left next to it
}

TEST_F(VariablesFileTest, ASaveThatFailsReturnsFalseAndDoesNotThrow) {
  write_text(file(), "a file where the folder should be");
  EXPECT_NO_THROW(save_variables_file(file() / "values.json", Variables()));
  EXPECT_FALSE(std::filesystem::exists(file() / "values.json"));
}

TEST_F(VariablesFileTest, BrokenJsonLeavesTheDefaults) {
  write_text(file(), "{\"platform\": {\"max_tilt_deg\": ");
  EXPECT_EQ(loaded().to_json(), Variables().to_json());
}

TEST_F(VariablesFileTest, AFileOfTheWrongShapeLeavesTheDefaults) {
  for (const char* text : {"[1, 2]", "42", "\"text\"", "null", "", "{\"platform\": 5, \"glove\": [1]}"}) {
    write_text(file(), text);
    EXPECT_EQ(loaded().to_json(), Variables().to_json()) << text;
  }
}

TEST_F(VariablesFileTest, EachValueGoesThroughTheChecksOfTheBus) {
  write_text(file(), R"({"platform": {"max_tilt_deg": 40, "max_tilt_speed_deg_s": "fast", "glove_gain": 2},
                         "glove": {"vibration_intensity_pct": 40.5, "is_vibration_enabled": false},
                         "other": {"x": 1}})");
  const Json values = loaded().to_json();
  EXPECT_EQ(values["platform"]["max_tilt_deg"], 15.0);              // clamped
  EXPECT_EQ(values["platform"]["max_tilt_speed_deg_s"], 60.0);      // wrong type: the default stays
  EXPECT_EQ(values["platform"]["glove_gain"], 2.0);
  EXPECT_EQ(values["glove"]["vibration_intensity_pct"], 100);       // not a whole number: the default stays
  EXPECT_EQ(values["glove"]["is_vibration_enabled"], false);
}

// ---- in the bridge

TEST_F(VariablesFileTest, ABridgeThatStartsAgainHasTheValuesOfThePreviousOne) {
  start_bridge();
  send_variables(kPlatformKey, {{"max_tilt_deg", 6.0}});
  send_variables(kGloveKey, {{"vibration_intensity_pct", 20}});
  bridge_->stop();
  bridge_.reset();

  start_bridge();
  const auto payloads = payloads_of(ports_.latest().written);
  ASSERT_FALSE(payloads.empty());
  const auto settings = read_packet<serial::Settings>(payloads[0]);
  ASSERT_TRUE(settings.has_value());
  EXPECT_EQ(value_of(settings->max_tilt_deg), 6.0F);
  EXPECT_EQ(settings->vibration_intensity_pct, 20);
  EXPECT_EQ(published_on(topics::variables_spec(kPlatformKey)).back()["variables"][0]["value"], 6.0);
}

TEST_F(VariablesFileTest, ABridgeWithoutAFileStartsWithTheDefaultsAndSaysNothingAboutIt) {
  start_bridge();
  EXPECT_EQ(published_on(topics::variables_spec(kPlatformKey))[0]["variables"][0]["value"], 12.0);
  EXPECT_FALSE(std::filesystem::exists(variables_file()));  // nothing changed, nothing is written
}

TEST_F(VariablesFileTest, ABridgeWithABrokenFileGoesOnWithTheDefaults) {
  std::filesystem::create_directories(variables_file().parent_path());
  write_text(variables_file(), "not json at all");
  start_bridge();
  EXPECT_EQ(published_on(topics::variables_spec(kPlatformKey))[0]["variables"][0]["value"], 12.0);
}

TEST_F(VariablesFileTest, ManyChangesAreOneDelayedWrite) {
  start_bridge();
  send_variables(kPlatformKey, {{"max_tilt_deg", 5.0}});
  EXPECT_FALSE(std::filesystem::exists(variables_file()));
  for (int move = 0; move < 8; ++move) {  // a slider: 10 changes per second
    run_for(milliseconds(100));
    send_variables(kPlatformKey, {{"max_tilt_deg", 6.0 + move}});
    if (move < 7) {
      EXPECT_FALSE(std::filesystem::exists(variables_file())) << "written too early after " << move;
    }
  }
  run_for(milliseconds(300));
  ASSERT_TRUE(std::filesystem::exists(variables_file()));
  EXPECT_EQ(read_json(variables_file())["platform"]["max_tilt_deg"], 13.0);

  std::filesystem::remove(variables_file());  // no second write follows for the same changes
  run_for(milliseconds(5000));
  EXPECT_FALSE(std::filesystem::exists(variables_file()));
}

TEST_F(VariablesFileTest, ALaterChangeStartsANewDelay) {
  start_bridge();
  send_variables(kPlatformKey, {{"max_tilt_deg", 5.0}});
  run_for(milliseconds(1100));
  EXPECT_EQ(read_json(variables_file())["platform"]["max_tilt_deg"], 5.0);
  send_variables(kPlatformKey, {{"max_tilt_deg", 8.0}});
  EXPECT_EQ(read_json(variables_file())["platform"]["max_tilt_deg"], 5.0);
  run_for(milliseconds(1100));
  EXPECT_EQ(read_json(variables_file())["platform"]["max_tilt_deg"], 8.0);
}

TEST_F(VariablesFileTest, ChangesThatAreNotSavedYetAreSavedAtStop) {
  start_bridge();
  send_variables(kGloveKey, {{"filter_strength", 0.5}});
  EXPECT_FALSE(std::filesystem::exists(variables_file()));
  bridge_->stop();
  EXPECT_EQ(read_json(variables_file())["glove"]["filter_strength"], 0.5);
}

TEST_F(VariablesFileTest, AValueThatDoesNotChangeIsNotSaved) {
  start_bridge();
  send_variables(kPlatformKey, {{"max_tilt_deg", 12.0}, {"glove_gain", "loud"}});
  run_for(milliseconds(2000));
  bridge_->stop();
  EXPECT_FALSE(std::filesystem::exists(variables_file()));
}

TEST_F(VariablesFileTest, ASaveThatFailsDoesNotStopTheBridge) {
  write_text(folder_.path() / "config", "a file where the folder should be");
  start_bridge();
  send_variables(kPlatformKey, {{"max_tilt_deg", 5.0}});
  EXPECT_NO_THROW(run_for(milliseconds(2000)));
  EXPECT_FALSE(std::filesystem::exists(variables_file()));
  send_variables(kPlatformKey, {{"max_tilt_deg", 6.0}});  // the bridge still works
  EXPECT_FALSE(take_sent().empty());
}

}  // namespace
}  // namespace ondos::bridge
