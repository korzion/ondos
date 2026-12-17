// The gate of IF-02, called directly with times written out by hand.
#include <gtest/gtest.h>

#include <cmath>
#include <limits>

#include "game_state_gate.h"

namespace ondos::bridge {
namespace {

constexpr double kNow_s = 1000.0;
constexpr double kMaxAge_s = constants::kGameStateMaxAgeMs / 1000.0;

msg::GameState game_state(msg::State state, msg::Mode mode, std::optional<std::string> maze_id = "m1") {
  msg::GameState message;
  message.state = state;
  message.mode = mode;
  message.maze_id = std::move(maze_id);
  return message;
}

// A gate that got a game/state stamped age_s before kNow_s.
GameStateGate gate_with(msg::State state, msg::Mode mode, double age_s = 0.0,
                        std::optional<std::string> maze_id = "m1") {
  GameStateGate gate;
  gate.update(kNow_s - age_s, game_state(state, mode, std::move(maze_id)));
  return gate;
}

bool allows_ai_target(const GameStateGate& gate, const std::string& maze_id = "m1", double x_deg = 1.0,
                      double y_deg = -1.0) {
  return gate.allows_target(msg::Mode::kAi, maze_id, x_deg, y_deg, kNow_s);
}

TEST(GameStateGate, NothingIsAllowedBeforeTheFirstGameState) {
  const GameStateGate gate;
  EXPECT_FALSE(gate.is_fresh(kNow_s));
  EXPECT_FALSE(allows_ai_target(gate));
  EXPECT_FALSE(gate.allows_warning(kNow_s));
  EXPECT_FALSE(gate.is_playing_in_glove_mode(kNow_s));
}

TEST(GameStateGate, AFreshPlayingGameStateOfTheTopicsModeAllowsTheTarget) {
  EXPECT_TRUE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kAi)));
  EXPECT_TRUE(gate_with(msg::State::kPlaying, msg::Mode::kSimple)
                  .allows_target(msg::Mode::kSimple, "m1", 1.0, -1.0, kNow_s));
}

TEST(GameStateGate, ATargetOfAnotherModeThanTheGameStatesIsNotAllowed) {
  EXPECT_FALSE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kSimple)));
  EXPECT_FALSE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kGlove)));
  const GameStateGate gate = gate_with(msg::State::kPlaying, msg::Mode::kAi);
  EXPECT_FALSE(gate.allows_target(msg::Mode::kSimple, "m1", 1.0, 1.0, kNow_s));
}

TEST(GameStateGate, OnlyThePlayingStateAllowsATarget) {
  for (const msg::State state : {msg::State::kSetup, msg::State::kReady, msg::State::kPaused, msg::State::kFinished,
                                 msg::State::kEStop}) {
    EXPECT_FALSE(allows_ai_target(gate_with(state, msg::Mode::kAi))) << to_string(state);
  }
}

TEST(GameStateGate, ATargetOfAnotherMazeIsNotAllowed) {
  EXPECT_FALSE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kAi), "other"));
}

TEST(GameStateGate, ANullMazeIdAllowsNoTarget) {
  const GameStateGate gate = gate_with(msg::State::kPlaying, msg::Mode::kAi, 0.0, std::nullopt);
  EXPECT_FALSE(allows_ai_target(gate));
  EXPECT_FALSE(allows_ai_target(gate, ""));
}

TEST(GameStateGate, AGameStateOlderThanTheMaxAgeClosesTheGate) {
  EXPECT_TRUE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kAi, kMaxAge_s - 0.001)));
  EXPECT_FALSE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kAi, kMaxAge_s + 0.001)));
  EXPECT_FALSE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kAi, 5.0)));
}

TEST(GameStateGate, AGameStateFromTheFutureIsFresh) {
  EXPECT_TRUE(allows_ai_target(gate_with(msg::State::kPlaying, msg::Mode::kAi, -2.0)));
}

TEST(GameStateGate, TheGateAgesWithoutANewGameState) {
  GameStateGate gate;
  gate.update(kNow_s, game_state(msg::State::kPlaying, msg::Mode::kAi));
  EXPECT_TRUE(gate.allows_target(msg::Mode::kAi, "m1", 1.0, 1.0, kNow_s + 0.2));
  EXPECT_FALSE(gate.allows_target(msg::Mode::kAi, "m1", 1.0, 1.0, kNow_s + 0.4));
  EXPECT_FALSE(gate.is_fresh(kNow_s + 0.4));
}

TEST(GameStateGate, ATargetThatIsNotFiniteIsNotAllowed) {
  const GameStateGate gate = gate_with(msg::State::kPlaying, msg::Mode::kAi);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  const double infinity = std::numeric_limits<double>::infinity();
  for (const double bad : {nan, infinity, -infinity}) {
    EXPECT_FALSE(allows_ai_target(gate, "m1", bad, 1.0)) << bad;
    EXPECT_FALSE(allows_ai_target(gate, "m1", 1.0, bad)) << bad;
  }
}

TEST(GameStateGate, ATargetThatDoesNotFitAFloat32IsNotAllowed) {
  const GameStateGate gate = gate_with(msg::State::kPlaying, msg::Mode::kAi);
  EXPECT_FALSE(allows_ai_target(gate, "m1", 1e300, 1.0));  // would become inf in the packet
  EXPECT_FALSE(allows_ai_target(gate, "m1", 1.0, -1e300));
  EXPECT_FALSE(allows_ai_target(gate, "m1", 4e38, 1.0));
  const double largest_float = static_cast<double>(std::numeric_limits<float>::max());
  EXPECT_TRUE(allows_ai_target(gate, "m1", largest_float, -largest_float));
}

TEST(GameStateGate, TheLastGameStateCountsAlsoWhenItsTimestampIsOlder) {
  GameStateGate gate;
  gate.update(kNow_s, game_state(msg::State::kPlaying, msg::Mode::kAi));
  EXPECT_TRUE(allows_ai_target(gate));
  // older: a retained message of a past run
  gate.update(kNow_s - 5.0, game_state(msg::State::kPlaying, msg::Mode::kAi));
  EXPECT_FALSE(allows_ai_target(gate));
  EXPECT_FALSE(gate.is_fresh(kNow_s));
}

TEST(GameStateGate, TheLastGameStateReplacesTheStateToo) {
  GameStateGate gate = gate_with(msg::State::kPlaying, msg::Mode::kAi);
  gate.update(kNow_s, game_state(msg::State::kPaused, msg::Mode::kAi));
  EXPECT_FALSE(allows_ai_target(gate));
}

TEST(GameStateGate, AWarningNeedsAFreshGameStateInGloveModeInAnyState) {
  for (const msg::State state : {msg::State::kSetup, msg::State::kPlaying, msg::State::kPaused, msg::State::kEStop}) {
    EXPECT_TRUE(gate_with(state, msg::Mode::kGlove).allows_warning(kNow_s)) << to_string(state);
  }
  EXPECT_FALSE(gate_with(msg::State::kPlaying, msg::Mode::kAi).allows_warning(kNow_s));
  EXPECT_FALSE(gate_with(msg::State::kPlaying, msg::Mode::kSimple).allows_warning(kNow_s));
  EXPECT_FALSE(gate_with(msg::State::kPlaying, msg::Mode::kGlove, 5.0).allows_warning(kNow_s));
}

TEST(GameStateGate, OnlyAPlayingGloveGameIsPlayingInGloveMode) {
  EXPECT_TRUE(gate_with(msg::State::kPlaying, msg::Mode::kGlove).is_playing_in_glove_mode(kNow_s));
  EXPECT_FALSE(gate_with(msg::State::kSetup, msg::Mode::kGlove).is_playing_in_glove_mode(kNow_s));
  EXPECT_FALSE(gate_with(msg::State::kPlaying, msg::Mode::kAi).is_playing_in_glove_mode(kNow_s));
  EXPECT_FALSE(gate_with(msg::State::kPlaying, msg::Mode::kGlove, 5.0).is_playing_in_glove_mode(kNow_s));
}

}  // namespace
}  // namespace ondos::bridge
