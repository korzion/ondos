// TopBar on the fake broker: the E-stop is enabled with the bus (E-R2), an unconfirmed E-stop is warned after 1 s
// (E-T4), and the state text, the progress text and the banners follow game/state, vision/ball and
// vision/edit_state.
#include "app/top_bar.h"

#include <gtest/gtest.h>

#include "app/widgets.h"
#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kBeforeConfirmTimeout{constants::kEStopConfirmTimeoutMs - 100};
constexpr milliseconds kAfterConfirmTimeout{200};

class TopBarTest : public CsAppTest {
 protected:
  void publish_platform(bool is_e_stop) {
    msg::PlatformState platform;
    platform.is_e_stop = is_e_stop;
    bridge_.publish(platform);
    run_for(loop_, kSettle);
  }

  TopBar top_bar_{loop_, app_bus_, sender_, ui_log_};
};

TEST(FormatElapsed, ShowsMinutesAndSeconds) {
  EXPECT_EQ(format_elapsed(0.0), "00:00");
  EXPECT_EQ(format_elapsed(75.9), "01:15");
  EXPECT_EQ(format_elapsed(3600.0), "60:00");
}

// The design calls the modes Glove, AI and PID; only the bus says simple.
TEST(ModeLabel, NamesTheModesAsTheDesignDoes) {
  EXPECT_STREQ(mode_label(msg::Mode::kGlove), "Glove");
  EXPECT_STREQ(mode_label(msg::Mode::kAi), "AI");
  EXPECT_STREQ(mode_label(msg::Mode::kSimple), "PID");
}

TEST_F(TopBarTest, EStopIsEnabledOnlyWhileTheBusIsConnected) {
  EXPECT_FALSE(top_bar_.is_e_stop_enabled());  // until the app reports the bus status
  top_bar_.set_banner(Banner::kBusNotConnected, false);
  EXPECT_TRUE(top_bar_.is_e_stop_enabled());
  top_bar_.set_banner(Banner::kBusNotConnected, true);
  EXPECT_FALSE(top_bar_.is_e_stop_enabled());
}

TEST_F(TopBarTest, EStopIsSentWithARequestId) {
  top_bar_.send_e_stop();
  run_for(loop_, kSettle);
  const std::vector<Json> commands = published_commands();
  ASSERT_EQ(commands.size(), 1U);
  EXPECT_EQ(commands[0].at("cmd"), "e_stop");
  EXPECT_TRUE(commands[0].at("request_id").is_string());
}

TEST_F(TopBarTest, AnUnconfirmedEStopIsWarnedAfterTheConfirmTimeout) {
  top_bar_.send_e_stop();
  run_for(loop_, kBeforeConfirmTimeout);
  EXPECT_FALSE(top_bar_.is_banner_on(Banner::kEStopNotConfirmed));
  run_for(loop_, kAfterConfirmTimeout);
  EXPECT_TRUE(top_bar_.is_banner_on(Banner::kEStopNotConfirmed));
}

TEST_F(TopBarTest, PlatformConfirmationClearsTheWarning) {
  top_bar_.send_e_stop();
  publish_platform(true);
  run_for(loop_, kBeforeConfirmTimeout + kAfterConfirmTimeout);
  EXPECT_FALSE(top_bar_.is_banner_on(Banner::kEStopNotConfirmed));
}

TEST_F(TopBarTest, EStopWithoutTheBusIsWarnedAtOnce) {
  fakes::set_broker_up(false);
  run_for(loop_, kSettle);
  top_bar_.send_e_stop();
  EXPECT_TRUE(top_bar_.is_banner_on(Banner::kEStopNotConfirmed));
  EXPECT_TRUE(published_commands().empty());
}

TEST_F(TopBarTest, StateTextShowsStateModeAndTime) {
  EXPECT_EQ(top_bar_.state_text(), "No game state");
  msg::GameState state;
  state.state = msg::State::kPlaying;
  state.mode = msg::Mode::kAi;
  state.elapsed_s = 75.4;
  game_manager_.publish(state);
  run_for(loop_, kSettle);
  EXPECT_EQ(top_bar_.state_text(), "playing · AI · 01:15");
}

TEST_F(TopBarTest, ProgressTextFollowsTheMazeAndTheDistance) {
  EXPECT_EQ(top_bar_.progress_text(), "");
  msg::GameState state;
  state.state = msg::State::kPlaying;
  game_manager_.publish(state);
  run_for(loop_, kSettle);
  EXPECT_EQ(top_bar_.progress_text(), "No maze");

  state.maze_id = "maze-1";
  game_manager_.publish(state);
  run_for(loop_, kSettle);
  EXPECT_EQ(top_bar_.progress_text(), "Distance unknown");

  state.distance_to_exit_cells = 11;
  game_manager_.publish(state);
  run_for(loop_, kSettle);
  EXPECT_EQ(top_bar_.progress_text(), "11 cells to the exit");

  state.distance_to_exit_cells = 1;
  game_manager_.publish(state);
  run_for(loop_, kSettle);
  EXPECT_EQ(top_bar_.progress_text(), "1 cell to the exit");
}

TEST_F(TopBarTest, WarningsPutTheEStopWarningFirst) {
  EXPECT_TRUE(top_bar_.warning_texts().empty());
  top_bar_.set_banner(Banner::kReplay, true);
  top_bar_.set_banner(Banner::kEStopNotConfirmed, true);
  top_bar_.set_banner(Banner::kNoGameManager, true);
  EXPECT_EQ(top_bar_.warning_texts(), (std::vector<std::string>{"E-stop not confirmed: use the E-stop button",
                                                                "No GameManager", "Replay"}));
}

TEST_F(TopBarTest, BallNotVisibleOnlyWhilePlaying) {
  msg::VisionBall ball;
  ball.is_visible = false;
  vision_.publish(ball);
  run_for(loop_, kSettle);
  EXPECT_FALSE(top_bar_.is_banner_on(Banner::kBallNotVisible));

  publish_game_state(msg::State::kPlaying);
  vision_.publish(ball);
  run_for(loop_, kSettle);
  EXPECT_TRUE(top_bar_.is_banner_on(Banner::kBallNotVisible));

  publish_game_state(msg::State::kPaused);
  EXPECT_FALSE(top_bar_.is_banner_on(Banner::kBallNotVisible));
}

TEST_F(TopBarTest, MazeChangeIsShownWhileTheEditStateIsNotClear) {
  msg::VisionEditState edit;
  edit.state = msg::EditState::kHandPresent;
  edit.reason = msg::EditReason::kHand;
  vision_.publish(edit);
  run_for(loop_, kSettle);
  EXPECT_TRUE(top_bar_.is_banner_on(Banner::kMazeChange));
  EXPECT_EQ(top_bar_.warning_texts(), std::vector<std::string>{"Maze change: hand"});

  edit.state = msg::EditState::kClear;
  edit.reason.reset();
  vision_.publish(edit);
  run_for(loop_, kSettle);
  EXPECT_FALSE(top_bar_.is_banner_on(Banner::kMazeChange));
}

}  // namespace
}  // namespace ondos::control_station
