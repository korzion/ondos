// Shared rules (#266): variable types, ranges and defaults, and the commands allowed in each game state.
// Expected values are written out from A.7 ... E.7 and the IF-07 command table, not read from the generated code.
#include <gtest/gtest.h>

#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/command_rules.h"
#include "ondos/generated/topics.h"
#include "ondos/variable_rules.h"
#include "ondos_rules.h"

namespace ondos {
namespace {

const std::vector<std::string> kKeys = {"platform", "glove", "vision", "ai", "pid", "game", "cs"};

TEST(VariableRules, EveryKeyHasARuleForEachOfItsNames) {
  for (const std::string& key : kKeys) {
    std::vector<std::string_view> names;
    for (const VariableRule& rule : variable_rules(key)) {
      names.push_back(rule.name);
    }
    EXPECT_EQ(names, variable_names(key)) << key;
  }
}

TEST(VariableRules, AnUnknownKeyThrows) {
  EXPECT_THROW(variable_rules("camera"), std::invalid_argument);
  EXPECT_THROW(check_variable_changes("camera", Json::object()), std::invalid_argument);
}

TEST(VariableRules, DefaultsKeepTheirType) {
  EXPECT_EQ(default_variables("glove").dump(),
            R"({"filter_strength":1.0,"is_vibration_enabled":true,"vibration_intensity_pct":100})");
  EXPECT_EQ(default_variables("ai")["model_version"], "none");
}

TEST(VariableRules, AValueInsideItsRangeIsTakenAsItIs) {
  const VariableChanges changes = check_variable_changes("platform", Json{{"max_tilt_deg", 9.5}});
  EXPECT_FALSE(changes.is_rejected());
  EXPECT_TRUE(changes.limited.empty());
  EXPECT_EQ(changes.values, (Json{{"max_tilt_deg", 9.5}}));
}

TEST(VariableRules, TheLimitsThemselvesAreAllowed) {
  for (const double limit : {0.0, 15.0}) {
    const VariableChanges changes = check_variable_changes("platform", Json{{"max_tilt_deg", limit}});
    EXPECT_TRUE(changes.limited.empty()) << limit;
    EXPECT_EQ(changes.values["max_tilt_deg"], limit);
  }
}

TEST(VariableRules, AValueOutsideItsRangeIsLimitedAndNamed) {
  const VariableChanges changes =
      check_variable_changes("platform", Json{{"max_tilt_deg", 40}, {"max_tilt_speed_deg_s", 1}});
  EXPECT_FALSE(changes.is_rejected());
  EXPECT_EQ(changes.values, (Json{{"max_tilt_deg", 15.0}, {"max_tilt_speed_deg_s", 20.0}}));
  EXPECT_EQ(changes.limited,
            (std::vector<std::string>{"max_tilt_deg limited to 15.0", "max_tilt_speed_deg_s limited to 20.0"}));
}

TEST(VariableRules, AnIntVariableIsRoundedAndHugeNumbersAreLimited) {
  EXPECT_EQ(check_variable_changes("game", Json{{"exit_hold_frames", 7.6}}).values.dump(), R"({"exit_hold_frames":8})");
  EXPECT_EQ(check_variable_changes("game", Json{{"exit_hold_frames", 1e300}}).values.dump(),
            R"({"exit_hold_frames":120})");
}

TEST(VariableRules, HalvesAreRoundedAwayFromZero) {
  EXPECT_EQ(check_variable_changes("game", Json{{"exit_hold_frames", 6.5}}).values["exit_hold_frames"], 7);
  EXPECT_EQ(check_variable_changes("vision", Json{{"exposure", -6.5}}).values["exposure"], -7);
}

TEST(VariableRules, AWrongTypeRejectsTheWholeMessage) {
  struct Case {
    std::string key;
    Json message;
    std::string rejection;
  };
  const std::vector<Case> cases = {
      {"platform", Json{{"glove_gain", 2}, {"max_tilt_deg", "9"}}, "max_tilt_deg must be a number"},
      {"platform", Json{{"max_tilt_deg", true}}, "max_tilt_deg must be a number"},
      {"glove", Json{{"is_vibration_enabled", 1}}, "is_vibration_enabled must be true or false"},
      {"cs", Json{{"recording_folder", 3}}, "recording_folder must be a text"},
  };
  for (const Case& c : cases) {
    const VariableChanges changes = check_variable_changes(c.key, c.message);
    EXPECT_EQ(changes.rejection, c.rejection);
    EXPECT_TRUE(changes.values.empty()) << c.rejection;
  }
}

TEST(VariableRules, FieldsThatAreNotVariablesAreLeftAlone) {
  const Json message{{"timestamp_s", 1.0}, {"writer", "cs_app"}, {"request_id", "7"}, {"time_limit_s", 60}};
  EXPECT_EQ(check_variable_changes("game", message).values, (Json{{"time_limit_s", 60.0}}));
}

TEST(VariableRules, TheSpecOfEveryKeyPassesTheMessageChecks) {
  for (const std::string& key : kKeys) {
    Json message = message_fields(build_variables_spec(key, Json::object()));
    message.update(Json{{"timestamp_s", 1.0}, {"seq", 0}, {"version", 1}, {"writer", config_key_owner(key)}});
    CheckLog log;
    EXPECT_TRUE(check_message(topics::variables_spec(key), message, log)) << key << ": " << log.rejection;
  }
}

TEST(VariableRules, TheSpecShowsTheValueInUseAndTheRule) {
  const msg::VariablesSpec spec = build_variables_spec("glove", Json{{"vibration_intensity_pct", 40}});
  ASSERT_EQ(spec.variables.size(), 3U);
  EXPECT_EQ(spec.variables[0].name, "is_vibration_enabled");
  EXPECT_EQ(spec.variables[0].value, true);
  EXPECT_FALSE(spec.variables[0].min.has_value());
  EXPECT_EQ(spec.variables[1].value, 40);
  EXPECT_EQ(spec.variables[1].default_value, 100);
  EXPECT_EQ(spec.variables[1].max, 100.0);
  EXPECT_TRUE(spec.variables[1].is_live);
}

TEST(VariableRules, TheFirmwareHeaderHasTheSameLimits) {
  EXPECT_FLOAT_EQ(rules::MAX_TILT_DEG_MAX, 15.0F);
  EXPECT_FLOAT_EQ(rules::MAX_TILT_DEG_DEFAULT, 12.0F);
  EXPECT_FLOAT_EQ(rules::MAX_TILT_SPEED_DEG_S_MIN, 20.0F);
  EXPECT_EQ(rules::VIBRATION_INTENSITY_PCT_MAX, 100);
  EXPECT_TRUE(rules::IS_VIBRATION_ENABLED_DEFAULT);
}

TEST(CommandRules, FollowTheIf07Table) {
  using msg::Command;
  using msg::State;
  const std::set<State> every_state = {State::kSetup,  State::kReady,    State::kPlaying,
                                       State::kPaused, State::kFinished, State::kEStop};
  const std::vector<std::pair<Command, std::set<State>>> table = {
      {Command::kStart, {State::kReady}},
      {Command::kPause, {State::kPlaying}},
      {Command::kResume, {State::kPaused}},
      {Command::kStop, {State::kPlaying, State::kPaused}},
      {Command::kNewGame, {State::kFinished}},
      {Command::kSetMode, {State::kSetup, State::kReady}},
      {Command::kEStop, every_state},
      {Command::kClearEStop, {State::kEStop}},
      {Command::kReadMaze, {State::kSetup, State::kReady, State::kPaused}},
      {Command::kCalibrateCamera, {State::kSetup, State::kReady}},
      {Command::kSetTarget, {State::kSetup, State::kReady}},
      {Command::kCalibrateGlove, {State::kSetup, State::kReady, State::kPaused}},
      {Command::kReplay, every_state},
      {Command::kReplayPause, every_state},
      {Command::kReplayResume, every_state},
      {Command::kReplayStop, every_state},
      {Command::kReplaySeek, every_state},
  };
  for (const auto& [cmd, allowed] : table) {
    for (const State state : every_state) {
      EXPECT_EQ(is_command_allowed(cmd, state), allowed.count(state) == 1)
          << msg::to_string(cmd) << " in " << msg::to_string(state);
    }
  }
}

}  // namespace
}  // namespace ondos
