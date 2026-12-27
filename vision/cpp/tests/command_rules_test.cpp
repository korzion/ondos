// Unit tests of Vision's command rules (vision/tests/test_command_rules.py, with the same cases).
#include <gtest/gtest.h>

#include <map>
#include <optional>
#include <set>

#include "ondos/command_rules.h"
#include "ondos/generated/topics.h"
#include "ondos/vision/command_rules.h"

namespace ondos::vision::tests {
namespace {

constexpr double kNowS = 1'000'000.0;
constexpr double kFreshAgeS = 0.05;
constexpr double kStaleAgeS = constants::kGameStateMaxAgeMs / 1000.0 + 0.1;

const std::set<msg::State> kAllStates = {msg::State::kSetup,  msg::State::kReady,    msg::State::kPlaying,
                                         msg::State::kPaused, msg::State::kFinished, msg::State::kEStop};

// Expected from the design document (IF-07 command table), written out independently of the code.
const std::map<msg::Command, std::set<msg::State>> kExpectedStates = {
    {msg::Command::kReadMaze, {msg::State::kSetup, msg::State::kReady, msg::State::kPaused}},
    {msg::Command::kCalibrateCamera, {msg::State::kSetup, msg::State::kReady}},
    {msg::Command::kSetTarget, {msg::State::kSetup, msg::State::kReady}},
};

Delivered<msg::GameState> game_state(msg::State state, double age_s) {
  Delivered<msg::GameState> delivered;
  delivered.message.state = state;
  delivered.envelope.writer = "game_manager";
  delivered.envelope.timestamp_s = kNowS - age_s;
  return delivered;
}

TEST(VisionCommandRules, FreshGameStateDecides) {
  for (const auto& [cmd, states] : kExpectedStates) {
    for (const msg::State state : kAllStates) {
      EXPECT_EQ(is_command_allowed(cmd, game_state(state, kFreshAgeS), kNowS), states.count(state) == 1)
          << to_string(cmd) << " in " << to_string(state);
    }
  }
}

TEST(VisionCommandRules, WithoutGameStateTheVisionCommandsAreAccepted) {
  for (const auto& entry : kExpectedStates) {
    EXPECT_TRUE(is_command_allowed(entry.first, std::nullopt, kNowS)) << to_string(entry.first);
  }
}

TEST(VisionCommandRules, StaleGameStateCountsAsMissing) {
  for (const auto& entry : kExpectedStates) {
    EXPECT_TRUE(is_command_allowed(entry.first, game_state(msg::State::kPlaying, kStaleAgeS), kNowS))
        << to_string(entry.first);
  }
}

// Every command name but set_target, which the Python Vision does not know, is checked against Python in
// command_rules_comparison_test.cpp.
TEST(VisionCommandRules, ReadMazeCalibrateCameraAndSetTargetAreVisionCommands) {
  EXPECT_TRUE(is_vision_command(msg::Command::kReadMaze));
  EXPECT_TRUE(is_vision_command(msg::Command::kCalibrateCamera));
  EXPECT_TRUE(is_vision_command(msg::Command::kSetTarget));
  EXPECT_FALSE(is_vision_command(msg::Command::kStart));
}

TEST(VisionCommandRules, OtherCommandsAreNeverAllowed) {
  EXPECT_FALSE(is_command_allowed(msg::Command::kStart, std::nullopt, kNowS));
  EXPECT_FALSE(is_command_allowed(msg::Command::kStart, game_state(msg::State::kReady, kFreshAgeS), kNowS));
}

// The states come from the shared command table (shared/interfaces/commands.json), not from a table of Vision.
TEST(VisionCommandRules, SharedCommandTableHasTheDesignDocumentStates) {
  for (const auto& [cmd, states] : kExpectedStates) {
    for (const msg::State state : kAllStates) {
      EXPECT_EQ(ondos::is_command_allowed(cmd, state), states.count(state) == 1)
          << to_string(cmd) << " in " << to_string(state);
    }
  }
}

}  // namespace
}  // namespace ondos::vision::tests
