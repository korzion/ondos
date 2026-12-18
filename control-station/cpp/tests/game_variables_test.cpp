// Unit tests of the game variables (E.7, IF-07): clamping and game/variables_spec.
#include "game_manager/game_variables.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "game_manager/warning_rules.h"

namespace ondos::control_station {
namespace {

Json spec_entry(const GameVariables& values, const std::string& name) {
  const Json spec = message_fields(build_variables_spec(values));
  for (const Json& entry : spec.at("variables")) {
    if (entry.at("name") == name) {
      return entry;
    }
  }
  return Json();
}

TEST(GameVariables, ValuesInRangeAreTakenAsTheyAre) {
  const GameVariables next = apply_variable_changes(GameVariables{}, {{"not_moving_time_s", 4.5}});
  EXPECT_DOUBLE_EQ(next.not_moving_time_s, 4.5);
}

TEST(GameVariables, ValuesOutOfRangeAreClampedToTheLimits) {
  const GameVariables next = apply_variable_changes(GameVariables{}, {{"glove_lost_pause_s", 0.0}, {"time_limit_s", 9999}});
  EXPECT_DOUBLE_EQ(next.glove_lost_pause_s, 0.2);
  EXPECT_DOUBLE_EQ(next.time_limit_s, 600.0);
}

TEST(GameVariables, AWholeNumberVariableIsRounded) {
  EXPECT_DOUBLE_EQ(apply_variable_changes(GameVariables{}, {{"exit_hold_frames", 7.6}}).exit_hold_frames, 8.0);
}

TEST(GameVariables, NamesThatAreNotGameVariablesAndNonNumbersAreSkipped) {
  const GameVariables next = apply_variable_changes(
      GameVariables{}, {{"timestamp_s", 5.0}, {"warning_cooldown_s", "x"}, {"away_hold_time_s", true}});
  EXPECT_DOUBLE_EQ(next.warning_cooldown_s, 3.0);
  EXPECT_DOUBLE_EQ(next.away_hold_time_s, 1.5);
}

TEST(GameVariables, AValueThatIsNotANumberMakesTheMessageInvalid) {
  EXPECT_EQ(find_invalid_variable({{"timestamp_s", 5.0}, {"request_id", "v1"}, {"warning_cooldown_s", 4}}),
            std::nullopt);
  EXPECT_EQ(find_invalid_variable({{"warning_cooldown_s", "x"}}), "warning_cooldown_s must be a number");
  EXPECT_EQ(find_invalid_variable({{"away_hold_time_s", true}}), "away_hold_time_s must be a number");
}

TEST(GameVariables, OnlyValuesOutsideTheLimitsAreReportedAsLimited) {
  const std::vector<std::string> limited =
      describe_limited_values({{"glove_lost_pause_s", 0.0}, {"time_limit_s", 9999}, {"exit_hold_frames", 7.6}});
  EXPECT_EQ(limited, (std::vector<std::string>{"glove_lost_pause_s limited to 0.2", "time_limit_s limited to 600.0"}));
}

TEST(GameVariables, TheSpecListsEveryVariableWithItsValueAndLimits) {
  GameVariables values;
  values.exit_hold_frames = 20;
  const Json spec = message_fields(build_variables_spec(values));
  EXPECT_EQ(spec.at("variables").size(), 8U);
  const Json frames = spec_entry(values, "exit_hold_frames");
  EXPECT_EQ(frames.at("value"), 20);
  EXPECT_EQ(frames.at("default"), 15);
  EXPECT_EQ(frames.at("min"), 1.0);
  EXPECT_EQ(frames.at("max"), 120.0);
  EXPECT_FALSE(frames.at("is_live").get<bool>());
  EXPECT_TRUE(frames.at("choices").is_null());
  EXPECT_TRUE(spec_entry(values, "not_moving_time_s").at("is_live").get<bool>());
}

TEST(WarningRules, IntensityStartsAtHalfAndReachesFullAfterOneMoreThresholdTime) {
  EXPECT_DOUBLE_EQ(warning_intensity_pct(0.0, 3.0), 50.0);
  EXPECT_DOUBLE_EQ(warning_intensity_pct(1.5, 3.0), 75.0);
  EXPECT_DOUBLE_EQ(warning_intensity_pct(9.0, 3.0), 100.0);
  EXPECT_DOUBLE_EQ(warning_intensity_pct(-1.0, 3.0), 50.0);
}

TEST(WarningRules, DistanceIsTheStraightLine) {
  EXPECT_DOUBLE_EQ(distance_mm(BoardPoint{0.0, 0.0}, BoardPoint{3.0, 4.0}), 5.0);
}

}  // namespace
}  // namespace ondos::control_station
