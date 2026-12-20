// GameWorld publishes a healthy game world and changes it field by field (fakes, virtual time, no broker).
#include "fixtures/game_world.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstddef>
#include <limits>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "tests/game_world_test_support.h"
#include "tests/platform_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;
using test_support::messages_on;
using test_support::run_for;

constexpr double kRateHz = 25.0;
constexpr milliseconds kPeriod{40};
// The tests keep the loop's clock half a period away from the ticks, so that floating-point time cannot decide
// whether a tick at the end of a run_for still counts.
constexpr milliseconds kHalfPeriod{20};
constexpr int kTicksPerEditState = 25;  // 1 s at 40 ms
constexpr double kSecondsPerMs = 0.001;
constexpr double kTimeToleranceS = 1e-6;  // a double near 1.8e9 s (Unix time) has steps of about 2e-7 s
// 30 Hz, the rate of the E tests, is 33.3 ms: the loop counts whole milliseconds, so the world runs at 33 ms.
constexpr double kRate30Hz = 30.0;
constexpr milliseconds kPeriodAt30Hz{33};
constexpr milliseconds kAwayFromTicksAt30Hz{16};
constexpr int kTicksAt30Hz = 5;

milliseconds ticks(int count) { return count * kPeriod; }

std::string maze_id_of(const Json& message) { return message.at("maze_id"); }

class GameWorldTest : public ::testing::Test {
 protected:
  void SetUp() override { fakes::reset(); }

  // Started, half a period before its first frame.
  void start_world(double rate_hz = kRateHz, milliseconds away_from_ticks = kHalfPeriod) {
    world_ = std::make_unique<GameWorld>(loop_, BusOptions{}, examples_, rate_hz);
    world_->start();
    run_for(loop_, away_from_ticks);
  }

  GameWorld& world() { return *world_; }

  EventLoop loop_;
  Json examples_ = test_support::world_examples(std::string(ONDOS_INTERFACES_DIR) + "/examples/messages.json");
  std::unique_ptr<GameWorld> world_;
};

TEST_F(GameWorldTest, StartConnectsBothStandInsAndPublishesTheMazeBeforeTheFirstFrame) {
  start_world();

  EXPECT_EQ(messages_on(topics::sys_online("vision")), std::vector<Json>{true});
  EXPECT_EQ(messages_on(topics::sys_online("bridge")), std::vector<Json>{true});
  const auto mazes = messages_on(topics::kVisionMaze);
  const auto maps = messages_on(topics::kPlanDistanceMap);
  ASSERT_EQ(mazes.size(), 1U);
  ASSERT_EQ(maps.size(), 1U);
  EXPECT_EQ(maze_id_of(mazes[0]), "demo");
  EXPECT_EQ(maze_id_of(maps[0]), "demo");
  EXPECT_EQ(mazes[0]["writer"], "vision");
  EXPECT_TRUE(messages_on(topics::kVisionBall).empty());
}

TEST_F(GameWorldTest, EveryPeriodSendsBallRouteGloveAndPlatformAndTheFirstFrameAnEditState) {
  start_world();
  run_for(loop_, ticks(3));

  for (const auto topic : {topics::kVisionBall, topics::kPlanRoute, topics::kGloveState, topics::kPlatformState}) {
    const auto messages = messages_on(topic);
    ASSERT_EQ(messages.size(), 3U) << topic;
    for (std::size_t i = 0; i < messages.size(); ++i) {
      EXPECT_EQ(messages[i]["seq"].get<std::size_t>(), i) << topic;
    }
  }
  const auto balls = messages_on(topics::kVisionBall);
  const double gap_s = balls[1]["timestamp_s"].get<double>() - balls[0]["timestamp_s"].get<double>();
  EXPECT_NEAR(gap_s, kPeriod.count() * kSecondsPerMs, kTimeToleranceS);
  EXPECT_EQ(messages_on(topics::kGloveState)[0]["writer"], "bridge");
  EXPECT_EQ(messages_on(topics::kPlatformState)[0]["writer"], "bridge");
  const auto edit_states = messages_on(topics::kVisionEditState);
  ASSERT_EQ(edit_states.size(), 1U);
  EXPECT_EQ(edit_states[0]["state"], "clear");
}

TEST_F(GameWorldTest, ThePeriodIsRoundedToWholeMilliseconds) {
  start_world(kRate30Hz, kAwayFromTicksAt30Hz);
  run_for(loop_, kTicksAt30Hz * kPeriodAt30Hz);

  const auto balls = messages_on(topics::kVisionBall);
  ASSERT_EQ(balls.size(), static_cast<std::size_t>(kTicksAt30Hz));
  for (std::size_t i = 1; i < balls.size(); ++i) {
    const double gap_s = balls[i]["timestamp_s"].get<double>() - balls[i - 1]["timestamp_s"].get<double>();
    EXPECT_NEAR(gap_s, kPeriodAt30Hz.count() * kSecondsPerMs, kTimeToleranceS);
  }
}

TEST_F(GameWorldTest, ARateWithoutAPeriodOfOneMillisecondIsRefused) {
  for (const double rate_hz : {0.0, -1.0, 5000.0, std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_THROW(GameWorld(loop_, BusOptions{}, examples_, rate_hz), std::invalid_argument) << rate_hz;
  }
}

TEST_F(GameWorldTest, AMissingExampleIsRefused) {
  Json examples = examples_;
  examples.erase(std::string(topics::kPlanRoute));
  EXPECT_THROW(GameWorld(loop_, BusOptions{}, examples, kRateHz), std::invalid_argument);
}

TEST_F(GameWorldTest, EachRouteCarriesTheSeqOfItsBall) {
  start_world();
  run_for(loop_, ticks(3));

  const auto balls = messages_on(topics::kVisionBall);
  const auto routes = messages_on(topics::kPlanRoute);
  ASSERT_EQ(routes.size(), balls.size());
  for (std::size_t i = 0; i < routes.size(); ++i) {
    EXPECT_EQ(routes[i]["ball_seq"], balls[i]["seq"]);
    EXPECT_EQ(routes[i]["status"], "valid");
    EXPECT_EQ(routes[i]["target_points_mm"], examples_["plan/route"]["target_points_mm"]);
  }
}

TEST_F(GameWorldTest, AHiddenBallHasNoVelocityAndAnInvalidRouteWithoutPoints) {
  start_world();
  world().change({{"is_ball_visible", false}});
  run_for(loop_, ticks(1));

  const Json ball = messages_on(topics::kVisionBall).back();
  EXPECT_EQ(ball["is_visible"], false);
  EXPECT_EQ(ball["vx_mm_s"], 0.0);
  EXPECT_EQ(ball["vy_mm_s"], 0.0);
  const Json route = messages_on(topics::kPlanRoute).back();
  EXPECT_EQ(route["status"], "invalid");
  EXPECT_EQ(route["target_points_mm"], Json::array());
  EXPECT_TRUE(route["distance_to_exit_cells"].is_null());
}

TEST_F(GameWorldTest, ARouteThatIsNotValidHasNoPointsAndNoDistance) {
  start_world();
  world().change({{"route_status", "no_path"}});
  run_for(loop_, ticks(1));

  const Json ball = messages_on(topics::kVisionBall).back();
  EXPECT_EQ(ball["vx_mm_s"], examples_["vision/ball"]["vx_mm_s"]);  // the ball is visible: its velocity stays
  const Json route = messages_on(topics::kPlanRoute).back();
  EXPECT_EQ(route["status"], "no_path");
  EXPECT_EQ(route["target_points_mm"], Json::array());
  EXPECT_TRUE(route["distance_to_exit_cells"].is_null());
}

TEST_F(GameWorldTest, ANewMazeIdIsPublishedAsANewScanAndTheSameOneIsNot) {
  start_world();
  world().change({{"maze_id", "maze-b"}});
  world().change({{"maze_id", "maze-b"}});
  run_for(loop_, ticks(1));

  const auto mazes = messages_on(topics::kVisionMaze);
  const auto maps = messages_on(topics::kPlanDistanceMap);
  ASSERT_EQ(mazes.size(), 2U);
  ASSERT_EQ(maps.size(), 2U);
  EXPECT_EQ(maze_id_of(mazes[1]), "maze-b");
  EXPECT_EQ(maze_id_of(maps[1]), "maze-b");
  EXPECT_EQ(maze_id_of(messages_on(topics::kPlanRoute).back()), "maze-b");
  EXPECT_EQ(maze_id_of(messages_on(topics::kVisionEditState).back()), "maze-b");
}

TEST_F(GameWorldTest, AChangedEditStateIsPublishedAtOnce) {
  start_world();
  world().change({{"edit_state", "hand_present"}});

  const auto edit_states = messages_on(topics::kVisionEditState);
  ASSERT_EQ(edit_states.size(), 1U);  // before the first frame
  EXPECT_EQ(edit_states[0]["state"], "hand_present");
}

TEST_F(GameWorldTest, TheEditStateComesAgainOneSecondAfterTheLastOne) {
  start_world();
  run_for(loop_, ticks(1));
  ASSERT_EQ(messages_on(topics::kVisionEditState).size(), 1U);

  run_for(loop_, ticks(kTicksPerEditState - 1));
  EXPECT_EQ(messages_on(topics::kVisionEditState).size(), 1U);
  run_for(loop_, ticks(1));
  EXPECT_EQ(messages_on(topics::kVisionEditState).size(), 2U);

  // A change in between publishes at once and starts the second again. It comes half a period after a tick, so the
  // next edit state waits for the 26th tick.
  world().change({{"edit_state", "occluded"}});
  run_for(loop_, ticks(kTicksPerEditState));
  EXPECT_EQ(messages_on(topics::kVisionEditState).size(), 3U);
  run_for(loop_, ticks(1));
  const auto edit_states = messages_on(topics::kVisionEditState);
  ASSERT_EQ(edit_states.size(), 4U);
  EXPECT_EQ(edit_states.back()["state"], "occluded");
}

TEST_F(GameWorldTest, AStoppedEditStateStreamSendsNothingUntilItIsBack) {
  start_world();
  world().change({{"is_edit_state_publishing", false}});
  run_for(loop_, ticks(2 * kTicksPerEditState));
  EXPECT_TRUE(messages_on(topics::kVisionEditState).empty());

  world().change({{"is_edit_state_publishing", true}});
  EXPECT_EQ(messages_on(topics::kVisionEditState).size(), 1U);
}

TEST_F(GameWorldTest, ThePlatformSendsTheEStopAndTheFaultAndCanStop) {
  start_world();
  world().change({{"is_e_stop", true}, {"fault", "imu"}});
  run_for(loop_, ticks(1));
  const Json state = messages_on(topics::kPlatformState).back();
  EXPECT_EQ(state["is_e_stop"], true);
  EXPECT_EQ(state["fault"], "imu");
  EXPECT_EQ(state["tilt_x_deg"], examples_["platform/state"]["tilt_x_deg"]);

  world().change({{"is_platform_publishing", false}});
  run_for(loop_, ticks(2));
  EXPECT_EQ(messages_on(topics::kPlatformState).size(), 1U);
  EXPECT_EQ(messages_on(topics::kGloveState).size(), 3U);  // the glove goes on
}

TEST_F(GameWorldTest, TheGloveSaysWhetherItIsConnected) {
  start_world();
  world().change({{"is_glove_connected", false}});
  run_for(loop_, ticks(1));

  const Json glove = messages_on(topics::kGloveState).back();
  EXPECT_EQ(glove["is_connected"], false);
  EXPECT_EQ(glove["battery_pct"], examples_["glove/state"]["battery_pct"]);
}

TEST_F(GameWorldTest, WithTheBallStreamOffOnlyTheTestsFramesCome) {
  start_world();
  world().change({{"is_ball_publishing", false}});
  run_for(loop_, ticks(2));
  EXPECT_TRUE(messages_on(topics::kVisionBall).empty());
  EXPECT_TRUE(messages_on(topics::kPlanRoute).empty());
  EXPECT_EQ(messages_on(topics::kGloveState).size(), 2U);

  world().publish_ball_frame(BallFrame{true, std::nullopt, false, std::nullopt, std::nullopt});
  const Json ball = messages_on(topics::kVisionBall).back();
  const Json route = messages_on(topics::kPlanRoute).back();
  EXPECT_EQ(ball["is_on_exit"], true);
  EXPECT_EQ(ball["x_mm"], examples_["vision/ball"]["x_mm"]);
  EXPECT_EQ(route["ball_seq"], ball["seq"]);
  EXPECT_EQ(route["distance_to_exit_cells"], examples_["plan/route"]["distance_to_exit_cells"]);
}

TEST_F(GameWorldTest, ATestFrameCanGiveAPositionAndADistanceOrAnUnknownDistance) {
  start_world();
  world().change({{"is_ball_publishing", false}});

  world().publish_ball_frame(BallFrame{false, BallFrame::PositionMm{10.5, -20.25}, true, 5, std::nullopt});
  const Json ball = messages_on(topics::kVisionBall).back();
  EXPECT_EQ(ball["is_on_exit"], false);
  EXPECT_EQ(ball["x_mm"], 10.5);
  EXPECT_EQ(ball["y_mm"], -20.25);
  EXPECT_EQ(messages_on(topics::kPlanRoute).back()["distance_to_exit_cells"], 5);

  world().publish_ball_frame(BallFrame{false, std::nullopt, true, std::nullopt, std::nullopt});
  EXPECT_TRUE(messages_on(topics::kPlanRoute).back()["distance_to_exit_cells"].is_null());
  EXPECT_EQ(messages_on(topics::kPlanRoute).back()["status"], "valid");
}

TEST_F(GameWorldTest, AHiddenTestFrameDropsTheGivenDistance) {
  start_world();
  world().change({{"is_ball_publishing", false}});

  world().publish_ball_frame(BallFrame{false, std::nullopt, true, 4, false});
  const Json ball = messages_on(topics::kVisionBall).back();
  EXPECT_EQ(ball["is_visible"], false);
  EXPECT_EQ(ball["vx_mm_s"], 0.0);
  const Json route = messages_on(topics::kPlanRoute).back();
  EXPECT_EQ(route["status"], "invalid");
  EXPECT_TRUE(route["distance_to_exit_cells"].is_null());
}

TEST_F(GameWorldTest, AnUnknownFieldIsRefusedAndNothingChanges) {
  start_world();
  EXPECT_THROW(world().change({{"is_e_stop", true}, {"is_estop", true}}), std::invalid_argument);
  EXPECT_THROW(world().change(Json::array()), std::invalid_argument);
  run_for(loop_, ticks(1));

  EXPECT_EQ(messages_on(topics::kPlatformState).back()["is_e_stop"], false);
}

TEST_F(GameWorldTest, AValueOfAnotherTypeIsRefusedAndNothingChanges) {
  start_world();
  EXPECT_THROW(world().change({{"is_e_stop", "true"}}), std::invalid_argument);
  EXPECT_THROW(world().change({{"maze_id", 7}}), std::invalid_argument);
  run_for(loop_, ticks(1));

  EXPECT_EQ(messages_on(topics::kPlatformState).back()["is_e_stop"], false);
  EXPECT_EQ(messages_on(topics::kVisionMaze).size(), 1U);  // no new scan
  EXPECT_EQ(maze_id_of(messages_on(topics::kPlanRoute).back()), "demo");
}

TEST_F(GameWorldTest, ADistanceWithoutItsFlagIsRefusedAndNothingIsSent) {
  start_world();
  world().change({{"is_ball_publishing", false}});
  run_for(loop_, ticks(1));
  const std::size_t balls_before = messages_on(topics::kVisionBall).size();

  EXPECT_THROW(world().publish_ball_frame(BallFrame{false, std::nullopt, false, 0, std::nullopt}),
               std::invalid_argument);
  EXPECT_EQ(messages_on(topics::kVisionBall).size(), balls_before);
}

TEST_F(GameWorldTest, ARefusedRateNamesGameWorld) {
  try {
    GameWorld world(loop_, BusOptions{}, examples_, 0.0);
    FAIL() << "a rate of 0 Hz was accepted";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("GameWorld"), std::string::npos) << error.what();
  }
}

TEST_F(GameWorldTest, ResetBringsBackTheHealthyWorld) {
  start_world();
  world().change({{"maze_id", "maze-b"},
                  {"edit_state", "rescanning"},
                  {"is_ball_visible", false},
                  {"is_e_stop", true},
                  {"is_glove_connected", false}});
  world().reset();
  run_for(loop_, ticks(1));

  EXPECT_EQ(maze_id_of(messages_on(topics::kVisionMaze).back()), "demo");
  EXPECT_EQ(messages_on(topics::kVisionEditState).back()["state"], "clear");
  EXPECT_EQ(messages_on(topics::kVisionBall).back()["is_visible"], true);
  EXPECT_EQ(messages_on(topics::kPlatformState).back()["is_e_stop"], false);
  EXPECT_EQ(messages_on(topics::kGloveState).back()["is_connected"], true);
}

TEST_F(GameWorldTest, NothingIsPublishedWhileTheBrokerIsDownAndSeqStartsAtZeroWhenItComesUp) {
  fakes::set_broker_up(false);
  start_world();
  run_for(loop_, ticks(3));
  EXPECT_TRUE(messages_on(topics::kVisionBall).empty());
  EXPECT_TRUE(messages_on(topics::kGloveState).empty());

  fakes::set_broker_up(true);
  run_for(loop_, ticks(2));

  for (const auto topic : {topics::kVisionBall, topics::kPlanRoute, topics::kGloveState, topics::kPlatformState}) {
    const auto messages = messages_on(topic);
    ASSERT_EQ(messages.size(), 2U) << topic;  // nothing held back from the ticks while it was down
    EXPECT_EQ(messages[0]["seq"], 0) << topic;
  }
  EXPECT_EQ(messages_on(topics::kVisionMaze).size(), 1U);  // retained: kept and sent once the broker is up
}

TEST_F(GameWorldTest, StartingTwiceKeepsOneTimer) {
  start_world();
  world().start();
  run_for(loop_, ticks(3));

  EXPECT_EQ(messages_on(topics::kVisionBall).size(), 3U);
  EXPECT_EQ(messages_on(topics::kVisionMaze).size(), 1U);
}

TEST_F(GameWorldTest, TheLoopGoesOnWithoutMessagesAfterTheWorldIsDestroyed) {
  start_world();
  run_for(loop_, ticks(2));
  world_.reset();

  EXPECT_NO_THROW(run_for(loop_, ticks(5)));
  EXPECT_EQ(messages_on(topics::kVisionBall).size(), 2U);
  EXPECT_EQ(messages_on(topics::sys_online("vision")), (std::vector<Json>{true, false}));
}

TEST_F(GameWorldTest, CloseTakesBothOfflineStopsTheFramesAndASecondCallDoesNothing) {
  start_world();
  run_for(loop_, ticks(2));
  world().close();
  world().close();
  run_for(loop_, ticks(3));

  EXPECT_EQ(messages_on(topics::sys_online("vision")), (std::vector<Json>{true, false}));
  EXPECT_EQ(messages_on(topics::sys_online("bridge")), (std::vector<Json>{true, false}));
  EXPECT_EQ(messages_on(topics::kVisionBall).size(), 2U);
  EXPECT_EQ(messages_on(topics::kGloveState).size(), 2U);
}

}  // namespace
}  // namespace ondos::control_station
