// Unit tests of the game variables (E.7, IF-07): defaults and limits from the shared rules, game/variables_spec. The
// checks of a cs/variables/game message are tested with the shared rules and through GameManager.
#include "game_manager/game_variables.h"

#include <gtest/gtest.h>

#include <cstddef>
#include <string>
#include <vector>

#include "game_manager/warning_rules.h"
#include "ondos/generated/topics.h"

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

TEST(GameVariables, DefaultsAreTheStartValuesOfE7) {
  const GameVariables values = default_game_variables();
  EXPECT_DOUBLE_EQ(values.not_moving_time_s, 3.0);
  EXPECT_DOUBLE_EQ(values.not_moving_radius_mm, 5.0);
  EXPECT_DOUBLE_EQ(values.away_hold_time_s, 1.5);
  EXPECT_DOUBLE_EQ(values.warning_cooldown_s, 3.0);
  EXPECT_DOUBLE_EQ(values.ball_lost_pause_s, 2.0);
  EXPECT_DOUBLE_EQ(values.glove_lost_pause_s, 1.0);
  EXPECT_DOUBLE_EQ(values.exit_hold_frames, 15.0);
  EXPECT_DOUBLE_EQ(values.time_limit_s, 0.0);
}

TEST(GameVariables, CheckedValuesAreTakenAndTheOthersKeepTheirValue) {
  const GameVariables next =
      apply_variable_changes(default_game_variables(), {{"not_moving_time_s", 4.5}, {"exit_hold_frames", 20}});
  EXPECT_DOUBLE_EQ(next.not_moving_time_s, 4.5);
  EXPECT_DOUBLE_EQ(next.exit_hold_frames, 20.0);
  EXPECT_DOUBLE_EQ(next.warning_cooldown_s, 3.0);
}

TEST(GameVariables, TheSpecListsEveryVariableWithItsValueAndLimits) {
  GameVariables values = default_game_variables();
  values.exit_hold_frames = 20;
  const Json spec = message_fields(build_variables_spec(values));
  // Written out, not taken from variables.json, so a renamed or removed variable fails here (#398 review).
  const std::vector<std::string> names = {"not_moving_time_s",  "not_moving_radius_mm", "away_hold_time_s",
                                          "warning_cooldown_s", "ball_lost_pause_s",    "glove_lost_pause_s",
                                          "exit_hold_frames",   "time_limit_s"};
  ASSERT_EQ(spec.at("variables").size(), names.size());
  for (std::size_t i = 0; i < names.size(); ++i) {
    EXPECT_EQ(spec.at("variables")[i].at("name"), names[i]);
  }
  const Json frames = spec_entry(values, "exit_hold_frames");
  EXPECT_EQ(frames.at("value").dump(), "20");
  EXPECT_EQ(frames.at("default").dump(), "15");
  EXPECT_EQ(frames.at("min"), 1.0);
  EXPECT_EQ(frames.at("max"), 120.0);
  EXPECT_FALSE(frames.at("is_live").get<bool>());
  EXPECT_TRUE(frames.at("choices").is_null());
  const Json still = spec_entry(values, "not_moving_time_s");
  EXPECT_EQ(still.at("value"), 3.0);
  EXPECT_TRUE(still.at("is_live").get<bool>());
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
