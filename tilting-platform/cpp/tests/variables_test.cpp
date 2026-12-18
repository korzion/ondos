// The variables of A.7 and B.7 and the IF-07 checks, as the Python tests of the bridge had them.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "fake_serial_link.h"
#include "ondos/generated/messages.h"
#include "variables.h"

namespace ondos::bridge {
namespace {

const double kNan = std::numeric_limits<double>::quiet_NaN();
const double kInfinity = std::numeric_limits<double>::infinity();

Json platform_value(const Variables& variables, const char* name) {
  return variables.to_json().at("platform").at(name);
}
Json glove_value(const Variables& variables, const char* name) { return variables.to_json().at("glove").at(name); }

TEST(Variables, StartAtTheDefaultsOfTheFirmware) {
  const Json expected = {{"platform",
                          {{"max_tilt_deg", 12.0},
                           {"max_tilt_speed_deg_s", 60.0},
                           {"glove_gain", 1.0},
                           {"glove_deadzone_deg", 1.5}}},
                         {"glove",
                          {{"is_vibration_enabled", true},
                           {"vibration_intensity_pct", 100},
                           {"filter_strength", 1.0}}}};
  EXPECT_EQ(Variables().to_json(), expected);
}

TEST(Variables, ANumberOutOfRangeIsClampedToMinAndMax) {
  Variables variables;
  EXPECT_TRUE(variables.update(kPlatformKey, {{"max_tilt_speed_deg_s", 5.0}}).is_changed);
  EXPECT_EQ(platform_value(variables, "max_tilt_speed_deg_s"), 20.0);
  EXPECT_TRUE(variables.update(kPlatformKey, {{"max_tilt_speed_deg_s", 500}}).is_changed);
  EXPECT_EQ(platform_value(variables, "max_tilt_speed_deg_s"), 120.0);
  EXPECT_TRUE(variables.update(kGloveKey, {{"vibration_intensity_pct", -3}}).is_changed);
  EXPECT_EQ(glove_value(variables, "vibration_intensity_pct"), 0);
}

TEST(Variables, VeryLargeNumbersAreClampedWithoutErrors) {
  Variables variables;
  variables.update(kPlatformKey, {{"max_tilt_deg", 1e300}});
  variables.update(kGloveKey, {{"vibration_intensity_pct", -1e300}, {"filter_strength", 1e39}});
  EXPECT_EQ(platform_value(variables, "max_tilt_deg"), 15.0);
  EXPECT_EQ(glove_value(variables, "vibration_intensity_pct"), 0);
  EXPECT_EQ(glove_value(variables, "filter_strength"), 1.0);
  variables.update(kPlatformKey, {{"max_tilt_deg", std::numeric_limits<std::uint64_t>::max()}});
  EXPECT_EQ(platform_value(variables, "max_tilt_deg"), 15.0);
}

TEST(Variables, WrongTypesNanAndInfinityAreDropped) {
  Variables variables;
  const std::vector<Json> bad_values = {kNan, kInfinity, -kInfinity, "12", nullptr, true, Json::array({3}),
                                        Json::object()};
  for (const Json& bad : bad_values) {
    EXPECT_FALSE(variables.update(kPlatformKey, {{"max_tilt_deg", bad}}).is_changed) << bad.dump();
  }
  EXPECT_FALSE(variables.update(kGloveKey, {{"vibration_intensity_pct", 40.5}}).is_changed);  // not a whole number
  EXPECT_FALSE(variables.update(kGloveKey, {{"vibration_intensity_pct", "40"}}).is_changed);
  EXPECT_EQ(variables.to_json(), Variables().to_json());
}

TEST(Variables, ABoolIsNeverANumberAndANumberIsNeverABool) {
  Variables variables;
  EXPECT_FALSE(variables.update(kGloveKey, {{"vibration_intensity_pct", true}, {"filter_strength", false}}).is_changed);
  EXPECT_FALSE(variables.update(kGloveKey, {{"is_vibration_enabled", 0}}).is_changed);
  EXPECT_FALSE(variables.update(kGloveKey, {{"is_vibration_enabled", "false"}}).is_changed);
  EXPECT_EQ(variables.to_json(), Variables().to_json());
  EXPECT_TRUE(variables.update(kGloveKey, {{"is_vibration_enabled", false}}).is_changed);
  EXPECT_EQ(glove_value(variables, "is_vibration_enabled"), false);
}

TEST(Variables, AFloatThatIsAWholeNumberFitsAWholeNumberVariable) {
  Variables variables;
  EXPECT_TRUE(variables.update(kGloveKey, {{"vibration_intensity_pct", 40.0}}).is_changed);
  EXPECT_TRUE(glove_value(variables, "vibration_intensity_pct").is_number_integer());
  EXPECT_EQ(glove_value(variables, "vibration_intensity_pct"), 40);
}

TEST(Variables, AnIntegerForANumberVariableIsStoredAsADouble) {
  Variables variables;
  EXPECT_TRUE(variables.update(kPlatformKey, {{"max_tilt_deg", 9}}).is_changed);
  EXPECT_TRUE(platform_value(variables, "max_tilt_deg").is_number_float());
  EXPECT_EQ(platform_value(variables, "max_tilt_deg"), 9.0);
}

TEST(Variables, TheSameValueIsNoChange) {
  Variables variables;
  EXPECT_FALSE(variables.update(kPlatformKey, {{"max_tilt_deg", 12.0}}).is_changed);
  EXPECT_TRUE(variables.update(kPlatformKey, {{"max_tilt_deg", 40.0}}).is_changed);  // clamped to 15
  EXPECT_FALSE(variables.update(kPlatformKey, {{"max_tilt_deg", 40.0}}).is_changed);  // clamped to 15 again: no change
  // clamped to 1.0, which it already is
  EXPECT_FALSE(variables.update(kGloveKey, {{"filter_strength", 7.0}}).is_changed);
}

TEST(Variables, SeveralChangesInOneMessageAreOneChange) {
  Variables variables;
  const VariablesUpdate update =
      variables.update(kPlatformKey, {{"max_tilt_deg", 5.0}, {"glove_gain", 2.0}, {"glove_deadzone_deg", 3.0}});
  EXPECT_TRUE(update.is_changed);
  EXPECT_EQ(platform_value(variables, "max_tilt_deg"), 5.0);
  EXPECT_EQ(platform_value(variables, "glove_gain"), 2.0);
  EXPECT_EQ(platform_value(variables, "glove_deadzone_deg"), 3.0);
}

TEST(Variables, NamesThatAreNotInTheTableAreIgnored) {
  Variables variables;
  const Json envelope_only = {{"not_a_variable", "COM7"}, {"timestamp_s", 1.0}, {"writer", "cs_app"}};
  EXPECT_FALSE(variables.update(kPlatformKey, envelope_only).is_changed);
  // a name of the other key
  EXPECT_FALSE(variables.update(kPlatformKey, {{"vibration_intensity_pct", 10}}).is_changed);
  EXPECT_FALSE(variables.update("vision", {{"camera_index", 2}}).is_changed);
  EXPECT_TRUE(variables.update(kPlatformKey, {{"not_a_variable", "COM7"}, {"max_tilt_deg", 9.0}}).is_changed);
  EXPECT_EQ(variables.to_json().at("glove"), Variables().to_json().at("glove"));
}

TEST(Variables, ChangesThatAreNotAnObjectAreIgnored) {
  Variables variables;
  EXPECT_FALSE(variables.update(kPlatformKey, Json::array({1, 2})).is_changed);
  EXPECT_FALSE(variables.update(kPlatformKey, nullptr).is_changed);
}

TEST(Variables, TheUpdateTellsWhatWasAcceptedLimitedOrRefused) {
  Variables variables;
  VariablesUpdate update = variables.update(kPlatformKey, {{"max_tilt_deg", 9.0}});
  EXPECT_TRUE(update.is_changed);
  EXPECT_TRUE(update.is_accepted);
  EXPECT_EQ(update.text, "");

  update = variables.update(kPlatformKey, {{"max_tilt_deg", 9.0}});  // the same as before is still accepted
  EXPECT_FALSE(update.is_changed);
  EXPECT_TRUE(update.is_accepted);

  update = variables.update(kPlatformKey,
                            {{"max_tilt_deg", 20.5}, {"glove_gain", "high"}, {"glove_deadzone_deg", nullptr}});
  EXPECT_TRUE(update.is_changed);
  EXPECT_TRUE(update.is_accepted);
  EXPECT_EQ(update.text,
            "max_tilt_deg: 20.5 limited to 15; glove_gain: expected a number, refused; "
            "glove_deadzone_deg: expected a number, refused");

  update = variables.update(kGloveKey, {{"vibration_intensity_pct", 40.5}, {"is_vibration_enabled", 1}});
  EXPECT_FALSE(update.is_changed);
  EXPECT_FALSE(update.is_accepted);
  EXPECT_EQ(update.text,
            "is_vibration_enabled: expected true or false, refused; "
            "vibration_intensity_pct: expected a whole number, refused");
}

TEST(Variables, ANumberIsWrittenInTheTextAsPeopleWriteIt) {
  Variables variables;
  EXPECT_EQ(variables.update(kPlatformKey, {{"max_tilt_deg", 20}}).text, "max_tilt_deg: 20 limited to 15");
  EXPECT_EQ(variables.update(kPlatformKey, {{"glove_gain", -0.25}}).text, "glove_gain: -0.25 limited to 0");
  EXPECT_EQ(variables.update(kPlatformKey, {{"max_tilt_deg", 1e300}}).text, "max_tilt_deg: 1e+300 limited to 15");
  EXPECT_EQ(variables.update(kGloveKey, {{"vibration_intensity_pct", -1e300}}).text,
            "vibration_intensity_pct: -1e+300 limited to 0");
  EXPECT_EQ(variables.update(kGloveKey, {{"vibration_intensity_pct", 250}}).text,
            "vibration_intensity_pct: 250 limited to 100");
  EXPECT_EQ(variables.update(kPlatformKey, {{"max_tilt_deg", std::nan("")}}).text,
            "max_tilt_deg: NaN and infinity are refused");
}

TEST(Variables, AMessageWithNoVariableOfTheKeyIsNotAccepted) {
  Variables variables;
  const VariablesUpdate update = variables.update(kPlatformKey, {{"vibration_intensity_pct", 10}});
  EXPECT_FALSE(update.is_accepted);
  EXPECT_EQ(update.text, "no variable of the key platform in the message");
  EXPECT_EQ(variables.update(kPlatformKey, Json::array({1})).text, "no variable of the key platform in the message");
}

TEST(Variables, TheSpecOfAKeyHasItsVariablesWithValueDefaultAndRange) {
  Variables variables;
  variables.update(kPlatformKey, {{"max_tilt_deg", 9.0}});
  const msg::VariablesSpec spec = variables.spec(kPlatformKey);
  ASSERT_EQ(spec.variables.size(), 4U);
  const msg::VariableSpecEntry& entry = spec.variables[0];
  EXPECT_EQ(entry.name, "max_tilt_deg");
  EXPECT_EQ(entry.value, 9.0);
  EXPECT_EQ(entry.default_value, 12.0);
  EXPECT_EQ(entry.min, 0.0);
  EXPECT_EQ(entry.max, 15.0);
  EXPECT_EQ(entry.step, 0.5);
  EXPECT_FALSE(entry.choices.has_value());
  EXPECT_TRUE(entry.is_live);
  EXPECT_EQ(entry.description, "Maximum allowed platform tilt angle.");
  EXPECT_EQ(spec.variables[1].name, "max_tilt_speed_deg_s");
  EXPECT_EQ(spec.variables[2].name, "glove_gain");
  EXPECT_EQ(spec.variables[3].name, "glove_deadzone_deg");
}

TEST(Variables, ASwitchHasNoRangeAndAWholeNumberIsAnInteger) {
  const msg::VariablesSpec spec = Variables().spec(kGloveKey);
  ASSERT_EQ(spec.variables.size(), 3U);
  const msg::VariableSpecEntry& is_vibration_enabled = spec.variables[0];
  EXPECT_EQ(is_vibration_enabled.name, "is_vibration_enabled");
  EXPECT_EQ(is_vibration_enabled.value, true);
  EXPECT_FALSE(is_vibration_enabled.min.has_value());
  EXPECT_FALSE(is_vibration_enabled.max.has_value());
  EXPECT_FALSE(is_vibration_enabled.step.has_value());
  EXPECT_TRUE(spec.variables[1].value.is_number_integer());
  EXPECT_TRUE(spec.variables[1].default_value.is_number_integer());
  EXPECT_EQ(spec.variables[2].name, "filter_strength");
}

TEST(Variables, TheSpecPassesTheChecksOfTheBus) {
  for (const std::string_view key : {kPlatformKey, kGloveKey}) {
    Json message = message_fields(Variables().spec(key));
    message["timestamp_s"] = 1.0;
    message["seq"] = 0;
    message["version"] = 1;
    message["writer"] = "bridge";
    CheckLog log;
    EXPECT_TRUE(check_message(topics::variables_spec(key), message, log)) << log.rejection;
  }
}

TEST(Variables, SettingsHoldTheValuesOfBothKeys) {
  Variables variables;
  variables.update(kPlatformKey, {{"max_tilt_deg", 5.0}, {"max_tilt_speed_deg_s", 90.0}, {"glove_gain", 2.5},
                                  {"glove_deadzone_deg", 0.5}});
  variables.update(kGloveKey,
                   {{"is_vibration_enabled", false}, {"vibration_intensity_pct", 40}, {"filter_strength", 0.25}});
  const serial::Settings settings = variables.settings();
  EXPECT_EQ(settings.msg_type, serial::MSG_SETTINGS);
  EXPECT_EQ(value_of(settings.max_tilt_deg), 5.0F);
  EXPECT_EQ(value_of(settings.max_tilt_speed_deg_s), 90.0F);
  EXPECT_EQ(value_of(settings.glove_gain), 2.5F);
  EXPECT_EQ(value_of(settings.glove_deadzone_deg), 0.5F);
  EXPECT_EQ(settings.is_vibration_enabled, 0);
  EXPECT_EQ(settings.vibration_intensity_pct, 40);
  EXPECT_EQ(value_of(settings.filter_strength), 0.25F);
}

}  // namespace
}  // namespace ondos::bridge
