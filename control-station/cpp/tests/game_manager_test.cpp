// Unit tests of GameManager: the rules of section 5 and IF-05, one rule per test.
#include "game_manager/game_manager.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ondos/generated/topics.h"
#include "tests/game_manager_harness.h"

namespace ondos::control_station {
namespace {

using msg::Command;
using test_support::GameManagerHarness;

constexpr double kFrameS = 0.033;  // one camera frame at 30 Hz
constexpr double kShortS = 0.05;   // well inside every freshness limit
constexpr double kEStopConfirmS = constants::kEStopConfirmTimeoutMs / 1000.0;

// Sends on-exit frames, each with fresh live inputs, until count frames are sent.
void send_exit_frames(GameManagerHarness& h, int count, bool is_on_exit = true) {
  for (int frame = 0; frame < count; ++frame) {
    h.advance_s(kFrameS);
    h.send_live_inputs(false);
    h.ball(0.0, 0.0, true, is_on_exit);
  }
}

// Keeps every input fresh for duration_s, with the ball at (x_mm, y_mm) and the route at distance_cells.
void play_for(GameManagerHarness& h, double duration_s, double x_mm = 0.0, double y_mm = 0.0,
              int distance_cells = test_support::kStartDistanceCells) {
  for (double t = 0.0; t < duration_s; t += kShortS) {
    h.advance_s(kShortS);
    h.edit_state();
    h.platform();
    h.glove();
    h.ball(x_mm, y_mm);
    h.route(distance_cells);
    h.tick();
  }
}

// ------------------------------------------------------------------ setup and ready

TEST(GameManager, StartsInSetupAndPublishesTheSpecOnTheFirstTick) {
  GameManagerHarness h;
  h.tick();
  EXPECT_EQ(h.state(), "setup");
  EXPECT_EQ(h.last_state().at("result"), "none");
  EXPECT_TRUE(h.last_state().at("game_id").is_null());
  EXPECT_EQ(h.messages_on(topics::variables_spec("game")).size(), 1U);
  h.tick();
  EXPECT_EQ(h.messages_on(topics::variables_spec("game")).size(), 1U);
}

TEST(GameManager, EntersReadyWithAGameIdOnceTheMazeHasAPath) {
  GameManagerHarness h;
  h.maze();
  EXPECT_EQ(h.published.size(), 0U);
  h.distance_map();
  EXPECT_EQ(h.state(), "ready");
  EXPECT_EQ(h.last_state().at("game_id").get<std::string>().size(), std::string("YYYYMMDD-HHMMSS").size());
  EXPECT_EQ(h.last_state().at("maze_id"), test_support::kMazeId);
}

TEST(GameManager, StaysInSetupWithoutAPathOrWithAMapOfAnotherMaze) {
  GameManagerHarness h;
  h.maze();
  h.distance_map(test_support::kMazeId, {{-1, 1}, {1, 0}});  // the start cell cannot reach the exit
  h.distance_map("other-maze");
  h.tick();
  EXPECT_EQ(h.state(), "setup");
}

TEST(GameManager, StaysInSetupWithAMapForAnotherTarget) {  // IF-04, change row 16
  GameManagerHarness h;
  h.maze_target_cell = Cell{0, 1};
  h.maze();
  h.distance_map();  // still built to the exit marker
  EXPECT_EQ(h.published.size(), 0U);
  h.plan_target_cell = Cell{0, 1};
  h.distance_map();
  EXPECT_EQ(h.state(), "ready");
}

TEST(GameManager, WithoutAStartCellAnyCellThatReachesTheExitIsEnough) {
  GameManagerHarness h;
  h.maze(test_support::kMazeId, std::nullopt);
  h.distance_map(test_support::kMazeId, {{-1, -1}, {-1, 0}});
  h.tick();
  EXPECT_EQ(h.state(), "setup");
  h.distance_map(test_support::kMazeId, {{-1, -1}, {1, 0}});
  EXPECT_EQ(h.state(), "ready");
}

// ------------------------------------------------------------------ start

TEST(GameManager, StartsWhenEveryConditionHolds) {
  GameManagerHarness h;
  h.start_playing();
  EXPECT_EQ(h.state(), "playing");
}

TEST(GameManager, RefusesStartOutsideReady) {
  GameManagerHarness h;
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.last_reply().at("result"), "rejected");
  EXPECT_EQ(h.last_reply().at("reason"), "not allowed in setup");
}

TEST(GameManager, RefusesStartWithAHandInThePlayfield) {
  GameManagerHarness h;
  h.make_ready();
  h.edit_state(msg::EditState::kHandPresent);
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.state(), "ready");
  EXPECT_EQ(h.last_reply().at("reason"), "playfield not clear");
}

TEST(GameManager, RefusesStartWhileVisionIsOffline) {
  GameManagerHarness h;
  h.make_ready();
  h.game_manager().on_online("vision", false);
  h.command(Command::kStart);
  EXPECT_EQ(h.state(), "ready");
}

TEST(GameManager, RefusesStartWithoutTheGloveInGloveModeOnly) {
  GameManagerHarness h;
  h.make_ready();
  h.glove(false);
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.last_reply().at("reason"), "glove not connected");
  h.command(Command::kSetMode, "r2", msg::Mode::kSimple);
  h.command(Command::kStart, "r3");
  EXPECT_EQ(h.state(), "playing");
}

TEST(GameManager, RefusesStartWithTheFaultOfThePlatform) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(false, msg::Fault::kMotor);
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.state(), "ready");
  EXPECT_EQ(h.last_reply().at("reason"), "platform fault motor");
}

TEST(GameManager, RefusesStartWithoutAFreshPlatformState) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(false, msg::Fault::kMotor);
  h.advance_s(0.201);
  h.edit_state();
  h.glove();
  h.ball(0.0, 0.0);
  h.route(test_support::kStartDistanceCells);
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.last_reply().at("reason"), "no fresh platform/state");  // an old fault says nothing about now
}

TEST(GameManager, RefusesStartWithTheBallOutsideTheStartCell) {
  GameManagerHarness h;
  h.make_ready();
  h.route(test_support::kStartDistanceCells, Cell{1, 0});
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.last_reply().at("reason"), "ball not in the start cell");
}

TEST(GameManager, RefusesStartWithoutAValidRouteForTheCurrentMaze) {
  GameManagerHarness h;
  h.make_ready();
  h.route(test_support::kStartDistanceCells, test_support::kStartCell, msg::RouteStatus::kNoPath);
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.last_reply().at("reason"), "no fresh valid route for the current maze");
  h.route(test_support::kStartDistanceCells, test_support::kStartCell, msg::RouteStatus::kValid, "old-maze");
  h.command(Command::kStart, "r2");
  EXPECT_EQ(h.state(), "ready");
}

// set_target in ready: vision/maze comes again with the same maze_id and the new target; a route to the old target
// must not start the game (IF-04, change row 16).
TEST(GameManager, RefusesStartWithARouteForAnotherTarget) {
  GameManagerHarness h;
  h.make_ready();
  h.maze_target_cell = Cell{0, 1};
  h.maze();
  h.command(Command::kStart, "r1");
  // The old route also gives no ball cell, so the start cell cannot be checked either.
  EXPECT_EQ(h.last_reply().at("reason"), "no fresh valid route for the current maze; ball not in the start cell");
  h.plan_target_cell = Cell{0, 1};
  h.distance_map();
  h.route();
  h.command(Command::kStart, "r2");
  EXPECT_EQ(h.state(), "playing");
}

TEST(GameManager, RefusesStartWithAStaleRoute) {
  GameManagerHarness h;
  h.make_ready();
  h.advance_s(0.301);
  h.edit_state();
  h.platform();
  h.glove();
  h.ball();
  h.command(Command::kStart, "r1");
  EXPECT_EQ(h.state(), "ready");
}

// ------------------------------------------------------------------ replies (bus fix 2)

TEST(GameManager, AnswersOnlyCommandsWithARequestId) {
  GameManagerHarness h;
  h.command(Command::kSetMode, std::nullopt, msg::Mode::kAi);
  EXPECT_TRUE(h.messages_on(topics::sys_reply(kGameManagerProgram)).empty());
  h.command(Command::kSetMode, "abc-1", msg::Mode::kAi);
  const Json reply = h.last_reply();
  EXPECT_EQ(reply.at("request_id"), "abc-1");
  EXPECT_EQ(reply.at("cmd"), "set_mode");
  EXPECT_EQ(reply.at("result"), "done");  // a command that finishes at once (IF-07, #367)
  EXPECT_TRUE(reply.at("reason").is_null());
}

TEST(GameManager, LeavesTheAnswersOfOtherProgramsToThem) {
  GameManagerHarness h;
  for (Command cmd : {Command::kReadMaze, Command::kCalibrateCamera, Command::kCalibrateGlove, Command::kReplayStop}) {
    h.command(cmd, "r1");
  }
  EXPECT_TRUE(h.messages_on(topics::sys_reply(kGameManagerProgram)).empty());
}

// Every GameManager command in a state where IF-07 does not allow it: rejected, and the state stays (#398 review).
TEST(GameManager, RefusesEachCommandInAStateThatDoesNotAllowIt) {
  const std::vector<Command> refused_in_setup = {Command::kStart,   Command::kPause,   Command::kResume,
                                                 Command::kStop,    Command::kNewGame, Command::kClearEStop};
  const std::vector<Command> refused_in_playing = {Command::kStart, Command::kResume, Command::kNewGame,
                                                   Command::kSetMode, Command::kClearEStop};
  for (Command cmd : refused_in_setup) {
    GameManagerHarness h;
    h.command(cmd, "r1", msg::Mode::kAi);
    h.tick();  // game/state comes with the first tick
    EXPECT_EQ(h.last_reply().at("result"), "rejected") << msg::to_string(cmd);
    EXPECT_EQ(h.last_reply().at("reason"), "not allowed in setup") << msg::to_string(cmd);
    EXPECT_EQ(h.state(), "setup") << msg::to_string(cmd);
  }
  for (Command cmd : refused_in_playing) {
    GameManagerHarness h;
    h.start_playing();
    h.command(cmd, "r1", msg::Mode::kAi);
    h.tick();
    EXPECT_EQ(h.last_reply().at("result"), "rejected") << msg::to_string(cmd);
    EXPECT_EQ(h.last_reply().at("reason"), "not allowed in playing") << msg::to_string(cmd);
    EXPECT_EQ(h.state(), "playing") << msg::to_string(cmd);
  }
}

TEST(GameManager, RefusesSetModeWithoutAMode) {
  GameManagerHarness h;
  h.command(Command::kSetMode, "r1");
  EXPECT_EQ(h.last_reply().at("reason"), "no mode given");
}

// ------------------------------------------------------------------ pause and resume

TEST(GameManager, PausesAndResumesOnCommand) {
  GameManagerHarness h;
  h.start_playing();
  h.command(Command::kPause, "r1");
  EXPECT_EQ(h.state(), "paused");
  EXPECT_EQ(h.last_reply().at("result"), "done");
  h.send_live_inputs();
  h.command(Command::kResume, "r2");
  EXPECT_EQ(h.state(), "playing");
  EXPECT_EQ(h.last_reply().at("result"), "done");
}

TEST(GameManager, RefusesResumeWithAHandInThePlayfield) {
  GameManagerHarness h;
  h.start_playing();
  h.edit_state(msg::EditState::kHandPresent);
  EXPECT_EQ(h.state(), "paused");
  h.command(Command::kResume, "r1");
  EXPECT_EQ(h.state(), "paused");
  EXPECT_EQ(h.last_reply().at("reason"), "playfield not clear");
}

// Every other input stays fresh, so only the age of vision/edit_state can pause the game.
void play_without_edit_state(GameManagerHarness& h, int steps) {
  for (int step = 0; step < steps; ++step) {
    h.advance_s(kShortS);
    h.platform();
    h.glove();
    h.ball();
    h.route();
  }
}

TEST(GameManager, PausesWhenEditStateIsStale) {
  GameManagerHarness h;
  h.start_playing();
  play_without_edit_state(h, 39);  // 1.95 s < 2 s
  EXPECT_EQ(h.state(), "playing");
  play_without_edit_state(h, 2);
  EXPECT_EQ(h.state(), "paused");
}

TEST(GameManager, PausesWhenTheBallIsLostForBallLostPause) {
  GameManagerHarness h;
  h.start_playing();
  for (int frame = 0; frame < 59; ++frame) {  // 1.947 s < ball_lost_pause_s = 2 s
    h.advance_s(kFrameS);
    h.edit_state();
    h.platform();
    h.glove();
    h.ball(0.0, 0.0, false);
  }
  EXPECT_EQ(h.state(), "playing");
  h.advance_s(kFrameS * 2);
  h.edit_state();
  h.platform();
  h.glove();
  h.ball(0.0, 0.0, false);
  EXPECT_EQ(h.state(), "paused");
}

TEST(GameManager, PausesWhenPlatformStateIsStaleOrFaulted) {
  GameManagerHarness stale;
  stale.start_playing();
  stale.advance_s(0.201);
  stale.tick();
  EXPECT_EQ(stale.state(), "paused");

  GameManagerHarness faulted;
  faulted.start_playing();
  faulted.platform(false, msg::Fault::kMotor);
  EXPECT_EQ(faulted.state(), "paused");
}

TEST(GameManager, PausesWhenTheGloveIsLostInGloveMode) {
  GameManagerHarness h;
  h.start_playing();
  play_for(h, 0.5);
  h.glove(false);
  for (int step = 0; step < 19; ++step) {  // 0.95 s < glove_lost_pause_s = 1 s
    h.advance_s(kShortS);
    h.edit_state();
    h.platform();
    h.glove(false);
    h.ball();
    h.route();
  }
  EXPECT_EQ(h.state(), "playing");
  h.advance_s(kShortS * 2);
  h.glove(false);
  EXPECT_EQ(h.state(), "paused");
}

TEST(GameManager, KeepsTheElapsedTimeOverAPause) {
  GameManagerHarness h;
  h.start_playing();
  h.advance_s(2.0);
  h.command(Command::kPause);
  h.advance_s(5.0);
  h.tick();
  EXPECT_DOUBLE_EQ(h.last_state().at("elapsed_s").get<double>(), 2.0);
}

// ------------------------------------------------------------------ finish

TEST(GameManager, FinishesAfterExitHoldFramesInARow) {
  GameManagerHarness h;
  h.start_playing();
  send_exit_frames(h, 14);
  EXPECT_EQ(h.state(), "playing");
  send_exit_frames(h, 1);
  EXPECT_EQ(h.state(), "finished");
  EXPECT_EQ(h.last_state().at("result"), "completed");
}

TEST(GameManager, AFrameOffTheExitStartsTheCountAgain) {
  GameManagerHarness h;
  h.start_playing();
  send_exit_frames(h, 14);
  send_exit_frames(h, 1, false);
  send_exit_frames(h, 14);
  EXPECT_EQ(h.state(), "playing");
}

TEST(GameManager, APauseStartsTheExitCountAgain) {  // ASSUMPTION #98
  GameManagerHarness h;
  h.start_playing();
  send_exit_frames(h, 14);
  h.command(Command::kPause);
  h.command(Command::kResume);
  send_exit_frames(h, 14);
  EXPECT_EQ(h.state(), "playing");
}

TEST(GameManager, FinishesWithTimeoutAtTheTimeLimitFixedAtStart) {
  GameManagerHarness h;
  h.variables({{"time_limit_s", 10}});
  h.start_playing();
  h.variables({{"time_limit_s", 600}});  // a "next" variable: the running game keeps 10 s
  play_for(h, 9.9);
  EXPECT_EQ(h.state(), "playing");
  play_for(h, 0.2);
  EXPECT_EQ(h.state(), "finished");
  EXPECT_EQ(h.last_state().at("result"), "timeout");
}

TEST(GameManager, StopsAndStartsANewGameWithANewGameId) {
  GameManagerHarness h;
  h.start_playing();
  const Json first_id = h.last_state().at("game_id");
  h.command(Command::kStop, "r1");
  EXPECT_EQ(h.last_state().at("result"), "stopped");
  h.command(Command::kNewGame, "r2");  // in the same second: the id moves on by one second (#170)
  EXPECT_EQ(h.state(), "ready");
  EXPECT_EQ(h.last_state().at("result"), "none");
  EXPECT_NE(h.last_state().at("game_id"), first_id);
  EXPECT_EQ(h.last_reply().at("result"), "done");
}

TEST(GameManager, RefusesStopOutsideAGame) {
  GameManagerHarness h;
  h.make_ready();
  h.command(Command::kStop, "r1");
  EXPECT_EQ(h.last_reply().at("result"), "rejected");
}

// ------------------------------------------------------------------ E-stop

TEST(GameManager, AnEStopDuringAGameAbortsIt) {
  GameManagerHarness h;
  h.start_playing();
  h.command(Command::kEStop, "r1");
  EXPECT_EQ(h.state(), "e_stop");
  EXPECT_EQ(h.last_state().at("result"), "aborted");
  EXPECT_EQ(h.last_reply().at("result"), "done");
}

TEST(GameManager, ThePlatformEStopAlsoEntersEStop) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(true);
  EXPECT_EQ(h.state(), "e_stop");
  EXPECT_EQ(h.last_state().at("result"), "none");
}

// IF-07 (#367): clear_e_stop is accepted, then done once a newer platform/state shows is_e_stop = false.
TEST(GameManager, ClearEStopWaitsForANewerPlatformStateWithoutEStop) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(true);
  h.command(Command::kClearEStop, "r1");
  EXPECT_EQ(h.last_reply().at("result"), "accepted");
  EXPECT_EQ(h.state(), "e_stop");
  h.advance_s(kShortS);
  h.platform(true);
  EXPECT_EQ(h.state(), "e_stop");
  h.advance_s(kShortS);
  h.platform(false);
  EXPECT_NE(h.state(), "e_stop");
  EXPECT_EQ(h.last_reply().at("request_id"), "r1");
  EXPECT_EQ(h.last_reply().at("cmd"), "clear_e_stop");
  EXPECT_EQ(h.last_reply().at("result"), "done");
}

// IF-07 (#367): without the release within E_STOP_CONFIRM_TIMEOUT_MS the request fails and is forgotten, so a later
// release alone does not leave e_stop; clear_e_stop must be sent again.
TEST(GameManager, ClearEStopFailsWithoutAReleaseInTimeAndIsForgotten) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(true);
  h.command(Command::kClearEStop, "r1");
  h.advance_s(kEStopConfirmS - kShortS);
  h.platform(true);
  h.tick();
  EXPECT_EQ(h.last_reply().at("result"), "accepted");
  h.advance_s(kShortS * 2);  // past the timeout, clear of rounding
  h.tick();
  EXPECT_EQ(h.last_reply().at("result"), "failed");
  EXPECT_EQ(h.last_reply().at("reason"), "the platform still reports the E-stop");
  h.advance_s(kShortS);
  h.platform(false);
  EXPECT_EQ(h.state(), "e_stop");
  h.command(Command::kClearEStop, "r2");
  h.advance_s(kShortS);
  h.platform(false);
  EXPECT_NE(h.state(), "e_stop");
  EXPECT_EQ(h.last_reply().at("request_id"), "r2");
  EXPECT_EQ(h.last_reply().at("result"), "done");
}

// e_stop while a clear_e_stop waits ends it: a platform/state sent before the ESP32 handled the new e_stop must not
// leave e_stop (#376 review).
TEST(GameManager, AnEStopEndsTheWaitingClearEStop) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(true);
  h.command(Command::kClearEStop, "r1");
  h.advance_s(kShortS);
  h.command(Command::kEStop, "r2");
  EXPECT_EQ(h.last_reply().at("request_id"), "r2");
  EXPECT_EQ(h.last_reply().at("result"), "done");
  const std::vector<Json> replies = h.messages_on(topics::sys_reply(kGameManagerProgram));
  ASSERT_EQ(replies.size(), 3U);
  EXPECT_EQ(replies[1].at("request_id"), "r1");
  EXPECT_EQ(replies[1].at("result"), "failed");
  EXPECT_EQ(replies[1].at("reason"), "replaced by a newer e_stop");
  h.advance_s(kShortS);
  h.platform(false);
  EXPECT_EQ(h.state(), "e_stop");
}

// A second clear_e_stop replaces the waiting one; the first gets its last reply, so the app does not wait for it.
TEST(GameManager, ANewClearEStopEndsTheWaitingOne) {
  GameManagerHarness h;
  h.make_ready();
  h.platform(true);
  h.command(Command::kClearEStop, "r1");
  h.command(Command::kClearEStop, "r2");
  const std::vector<Json> replies = h.messages_on(topics::sys_reply(kGameManagerProgram));
  ASSERT_EQ(replies.size(), 3U);
  EXPECT_EQ(replies[1].at("request_id"), "r1");
  EXPECT_EQ(replies[1].at("result"), "failed");
  EXPECT_EQ(replies[1].at("reason"), "replaced by a newer clear_e_stop");
  EXPECT_EQ(replies[2].at("request_id"), "r2");
  EXPECT_EQ(replies[2].at("result"), "accepted");
}

TEST(GameManager, IgnoresAPlatformReleaseWithoutClearEStop) {
  GameManagerHarness h;
  h.command(Command::kEStop);
  h.advance_s(kShortS);
  h.platform(false);
  EXPECT_EQ(h.state(), "e_stop");
}

TEST(GameManager, RefusesClearEStopOutsideEStop) {
  GameManagerHarness h;
  h.command(Command::kClearEStop, "r1");
  EXPECT_EQ(h.last_reply().at("reason"), "not allowed in setup");
}

// ------------------------------------------------------------------ maze changes

TEST(GameManager, ANewMazeInReadyGivesANewGameId) {
  GameManagerHarness h;
  h.make_ready();
  const Json first_id = h.last_state().at("game_id");
  h.maze("maze-b");
  EXPECT_EQ(h.state(), "setup");
  h.distance_map("maze-b");
  EXPECT_EQ(h.state(), "ready");
  EXPECT_NE(h.last_state().at("game_id"), first_id);
}

TEST(GameManager, ANewMazeDuringPlayPauses) {
  GameManagerHarness h;
  h.start_playing();
  h.maze("maze-b");
  EXPECT_EQ(h.state(), "paused");
}

TEST(GameManager, ReadMazeInReadyWaitsForAMazePublishedAfterIt) {
  GameManagerHarness h;
  h.make_ready();
  h.advance_s(kShortS);
  h.command(Command::kReadMaze);
  EXPECT_EQ(h.state(), "setup");
  h.tick();
  EXPECT_EQ(h.state(), "setup");
  h.advance_s(kShortS);
  h.maze();  // the same walls: same maze_id
  EXPECT_EQ(h.state(), "ready");
}

// ------------------------------------------------------------------ mode

TEST(GameManager, TheModeButtonMovesTheModeOncePerPress) {
  GameManagerHarness h;
  h.platform(false, msg::Fault::kNone, 4);  // the first value is the baseline
  EXPECT_EQ(h.published.size(), 0U);
  h.platform(false, msg::Fault::kNone, 6);
  EXPECT_EQ(h.last_state().at("mode"), "simple");  // glove -> ai -> simple
  h.platform(false, msg::Fault::kNone, 0);         // an ESP32 restart only sets a new baseline
  h.platform(false, msg::Fault::kNone, 1);
  EXPECT_EQ(h.last_state().at("mode"), "glove");
}

TEST(GameManager, TheModeCannotChangeDuringAGame) {
  GameManagerHarness h;
  h.start_playing();
  h.command(Command::kSetMode, "r1", msg::Mode::kAi);
  EXPECT_EQ(h.last_reply().at("reason"), "not allowed in playing");
  h.platform(false, msg::Fault::kNone, 1);
  EXPECT_EQ(h.last_state().at("mode"), "glove");
}

// ------------------------------------------------------------------ cell, distance and progress

TEST(GameManager, ReportsTheCellAndProgressFromTheRoute) {
  GameManagerHarness h;
  h.start_playing();
  play_for(h, 0.2, 0.0, 0.0, 4);
  // The distance at the start of the game was kStartDistanceCells = 10.
  EXPECT_EQ(h.last_state().at("distance_to_exit_cells"), 4);
  EXPECT_DOUBLE_EQ(h.last_state().at("progress_pct").get<double>(), 60.0);
  EXPECT_EQ(h.last_state().at("cell"), (Json{{"row", 0}, {"col", 0}}));
}

TEST(GameManager, CellAndDistanceAreUnknownWhileTheBallIsNotVisible) {
  GameManagerHarness h;
  h.start_playing();
  h.ball(0.0, 0.0, false);
  h.tick();
  EXPECT_TRUE(h.last_state().at("cell").is_null());
  EXPECT_TRUE(h.last_state().at("distance_to_exit_cells").is_null());
}

// ------------------------------------------------------------------ warnings

TEST(GameManager, WarnsWhenTheBallStaysStillAndRepeatsAfterTheCooldown) {  // ASSUMPTION agreed in #100
  GameManagerHarness h;
  h.start_playing();
  play_for(h, 2.9);
  EXPECT_TRUE(h.messages_on(topics::kGameWarning).empty());
  play_for(h, 0.2);
  ASSERT_EQ(h.messages_on(topics::kGameWarning).size(), 1U);
  EXPECT_EQ(h.last_on(topics::kGameWarning).at("kind"), "not_moving");
  play_for(h, 2.8);
  EXPECT_EQ(h.messages_on(topics::kGameWarning).size(), 1U);
  play_for(h, 0.3);
  ASSERT_EQ(h.messages_on(topics::kGameWarning).size(), 2U);
  EXPECT_DOUBLE_EQ(h.last_on(topics::kGameWarning).at("intensity_pct").get<double>(), 100.0);
}

TEST(GameManager, DoesNotWarnWhileTheBallMoves) {
  GameManagerHarness h;
  h.start_playing();
  for (int step = 0; step < 100; ++step) {
    play_for(h, kShortS, step * 6.0, 0.0);  // 6 mm a step > not_moving_radius_mm = 5 mm
  }
  EXPECT_TRUE(h.messages_on(topics::kGameWarning).empty());
}

TEST(GameManager, WarnsWhenTheBallStaysFurtherFromTheExit) {
  GameManagerHarness h;
  h.variables({{"not_moving_time_s", 30}});
  h.start_playing();
  play_for(h, 0.1, 0.0, 0.0, 5);
  play_for(h, 1.4, 0.0, 0.0, 6);
  EXPECT_TRUE(h.messages_on(topics::kGameWarning).empty());
  play_for(h, 0.2, 0.0, 0.0, 6);
  ASSERT_EQ(h.messages_on(topics::kGameWarning).size(), 1U);
  EXPECT_EQ(h.last_on(topics::kGameWarning).at("kind"), "away_from_exit");
}

TEST(GameManager, AResumeStartsTheWarningWindowsAgain) {  // ASSUMPTION #188
  GameManagerHarness h;
  h.start_playing();
  play_for(h, 2.5);
  h.command(Command::kPause);
  h.advance_s(1.0);
  h.send_live_inputs();
  h.command(Command::kResume);
  play_for(h, 1.0);
  EXPECT_TRUE(h.messages_on(topics::kGameWarning).empty());
}

// ------------------------------------------------------------------ variables and restart

Json spec_value(const GameManagerHarness& h, std::string_view name) {
  const Json spec = h.last_on(topics::variables_spec("game"));
  for (const Json& variable : spec.at("variables")) {
    if (variable.at("name").get<std::string>() == name) {  // MSVC: Json == string_view is ambiguous (C2666)
      return variable.at("value");
    }
  }
  return Json();
}

// main.cpp passes the values of the variables file (IF-07, C++ versions); a game uses them from the start.
TEST(GameManager, StartsWithTheVariablesItIsGiven) {
  GameVariables saved = default_game_variables();
  saved.exit_hold_frames = 3;
  GameManagerHarness h(std::nullopt, saved);
  h.tick();
  EXPECT_EQ(spec_value(h, "exit_hold_frames"), 3);
  h.start_playing();
  send_exit_frames(h, 3);
  EXPECT_EQ(h.state(), "finished");
}

TEST(GameManager, ClampsVariablesAndReportsThemBack) {
  GameManagerHarness h;
  EXPECT_TRUE(h.variables({{"exit_hold_frames", 1000}, {"not_moving_time_s", 4.5}}));  // changed: main.cpp saves them
  EXPECT_EQ(spec_value(h, "exit_hold_frames"), 120);
  EXPECT_EQ(spec_value(h, "not_moving_time_s"), 4.5);
  EXPECT_TRUE(h.messages_on(topics::sys_reply(kGameManagerProgram)).empty());  // no request_id, no reply
}

// main.cpp writes the variables file only when on_variables says that a value changed.
TEST(GameManager, SaysThatNothingChangedWhenTheValuesAreTheSame) {
  GameManagerHarness h;
  EXPECT_FALSE(h.variables(Json::object()));
  EXPECT_FALSE(h.variables({{"exit_hold_frames", 15}, {"request_id", "v1"}}));  // the default
  EXPECT_EQ(h.last_reply().at("result"), "done");                               // the message is still accepted
  EXPECT_TRUE(h.variables({{"exit_hold_frames", 1000}}));
  EXPECT_FALSE(h.variables({{"exit_hold_frames", 2000}}));                            // limited to 120 again
  EXPECT_TRUE(h.variables({{"exit_hold_frames", 120}, {"not_moving_time_s", 4.5}}));  // one of the two is new
}

// IF-07 (#367): the owner of the key answers done, with cmd = null; a limited value is named in the reason.
TEST(GameManager, AnswersVariablesDoneAndNamesALimitedValue) {
  GameManagerHarness h;
  h.variables({{"not_moving_time_s", 4.5}, {"request_id", "v1"}});
  EXPECT_EQ(h.last_reply().at("request_id"), "v1");
  EXPECT_TRUE(h.last_reply().at("cmd").is_null());
  EXPECT_EQ(h.last_reply().at("result"), "done");
  EXPECT_TRUE(h.last_reply().at("reason").is_null());
  h.variables({{"exit_hold_frames", 1000}, {"request_id", "v2"}});
  EXPECT_EQ(h.last_reply().at("result"), "done");
  EXPECT_EQ(h.last_reply().at("reason"), "exit_hold_frames limited to 120");
}

// IF-07 checks: a clamped value is logged as a warning, also without request_id (no reply to carry it).
TEST(GameManager, LogsAWarningForALimitedValue) {
  GameManagerHarness h;
  testing::internal::CaptureStdout();
  h.variables({{"exit_hold_frames", 1000}});
  const std::string log = testing::internal::GetCapturedStdout();
  EXPECT_NE(log.find("warning: exit_hold_frames limited to 120"), std::string::npos) << log;
}

// IF-07 checks: a value of the wrong type makes the whole message rejected; no value of it is taken.
TEST(GameManager, RejectsVariablesWithAValueThatIsNotANumber) {
  GameManagerHarness h;
  EXPECT_FALSE(h.variables({{"exit_hold_frames", 20}, {"not_moving_time_s", "3"}, {"request_id", "v1"}}));
  EXPECT_EQ(h.last_reply().at("result"), "rejected");
  EXPECT_EQ(h.last_reply().at("reason"), "not_moving_time_s must be a number");
  h.tick();
  EXPECT_EQ(spec_value(h, "exit_hold_frames"), 15);
}

TEST(GameManager, AGameOfAPreviousRunBecomesAbortedAfterARestart) {
  msg::GameState previous;
  previous.state = msg::State::kPlaying;
  previous.mode = msg::Mode::kAi;
  previous.game_id = "20261214-140000";
  GameManagerHarness h(previous);
  h.tick();
  EXPECT_EQ(h.state(), "setup");
  EXPECT_EQ(h.last_state().at("mode"), "ai");
  EXPECT_EQ(h.last_state().at("game_id"), "20261214-140000");
  EXPECT_EQ(h.last_state().at("result"), "aborted");
}

TEST(GameManager, AFinishedGameOfAPreviousRunStartsWithNoResult) {
  msg::GameState previous;
  previous.state = msg::State::kFinished;
  previous.result = msg::Result::kCompleted;
  GameManagerHarness h(previous);
  h.tick();
  EXPECT_EQ(h.last_state().at("result"), "none");
}

}  // namespace
}  // namespace ondos::control_station
