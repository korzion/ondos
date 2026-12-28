// GamePanel on the fake broker: button states by the IF-07 table (E-T2), Resume only with a valid route for the
// current maze (section 5.5), the request_id and reply of a command, and the log.
#include "app/game_panel.h"

#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>  // the size of a window's content

#include <string>
#include <vector>

#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

using msg::Command;
using msg::State;
using Commands = std::vector<Command>;
using std::chrono::milliseconds;

constexpr char kMazeId[] = "maze-1";
constexpr char kOldMazeId[] = "maze-0";
constexpr milliseconds kPastReplyTimeout{constants::kCommandReplyTimeoutMs + 100};

class GamePanelTest : public CsAppTest {
 protected:
  void publish_maze(const std::string& maze_id) {
    msg::VisionMaze maze;
    maze.maze_id = maze_id;
    maze.cell_size_mm = 50.0;
    maze.wall_thickness_mm = 2.0;
    maze.wall_height_mm = 10.0;
    maze.exit_radius_mm = 10.0;
    maze.ball_diameter_mm = 12.0;
    maze.rows = 2;
    maze.cols = 2;
    maze.walls = {{0, 0}, {0, 0}};
    maze.exit_cell = Cell{1, 1};
    vision_.publish(maze);
    run_for(loop_, kSettle);
  }

  void publish_route(Bus& writer, const std::string& maze_id, msg::RouteStatus status = msg::RouteStatus::kValid) {
    msg::PlanRoute route;
    route.maze_id = maze_id;
    route.status = status;
    writer.publish(route);
    run_for(loop_, kSettle);
  }

  GamePanel panel_{app_bus_, sender_, ui_log_};
};

TEST_F(GamePanelTest, EveryButtonIsGreyBeforeTheFirstGameState) { EXPECT_TRUE(panel_.enabled_commands().empty()); }

TEST_F(GamePanelTest, ButtonsFollowTheCommandTableOfIf07) {
  publish_game_state(State::kSetup);
  EXPECT_EQ(panel_.enabled_commands(),
            (Commands{Command::kSetMode, Command::kReadMaze, Command::kCalibrateCamera, Command::kCalibrateGlove}));
  publish_game_state(State::kReady);
  EXPECT_EQ(panel_.enabled_commands(), (Commands{Command::kSetMode, Command::kStart, Command::kReadMaze,
                                                 Command::kCalibrateCamera, Command::kCalibrateGlove}));
  publish_game_state(State::kPlaying);
  EXPECT_EQ(panel_.enabled_commands(), (Commands{Command::kPause, Command::kStop}));
  publish_game_state(State::kPaused);  // no route yet: Resume stays grey
  EXPECT_EQ(panel_.enabled_commands(), (Commands{Command::kStop, Command::kReadMaze, Command::kCalibrateGlove}));
  publish_game_state(State::kFinished);
  EXPECT_EQ(panel_.enabled_commands(), (Commands{Command::kNewGame}));
  publish_game_state(State::kEStop);
  EXPECT_EQ(panel_.enabled_commands(), (Commands{Command::kClearEStop}));
}

TEST_F(GamePanelTest, NoStateGreysOutEveryButtonAgain) {
  publish_game_state(State::kReady);
  panel_.update_buttons(std::nullopt);  // the app: bus not connected or no GameManager
  EXPECT_TRUE(panel_.enabled_commands().empty());
}

TEST_F(GamePanelTest, ResumeNeedsAValidRouteForTheCurrentMaze) {
  publish_maze(kMazeId);
  publish_game_state(State::kPaused);
  publish_route(vision_, kOldMazeId);
  EXPECT_EQ(panel_.enabled_commands().front(), Command::kStop);

  publish_route(vision_, kMazeId, msg::RouteStatus::kNoPath);
  EXPECT_EQ(panel_.enabled_commands().front(), Command::kStop);

  publish_route(vision_, kMazeId);
  EXPECT_EQ(panel_.enabled_commands().front(), Command::kResume);
}

TEST_F(GamePanelTest, AReplayedRouteNeverEnablesResume) {
  publish_maze(kMazeId);
  publish_game_state(State::kPaused);
  publish_route(replay_, kMazeId);
  EXPECT_EQ(panel_.enabled_commands().front(), Command::kStop);
}

TEST_F(GamePanelTest, ACommandCarriesARequestIdAndShowsItsReply) {
  msg::CsCommand start;
  start.cmd = Command::kStart;
  panel_.send_command(start);
  run_for(loop_, kSettle);

  const std::vector<Json> commands = published_commands();
  ASSERT_EQ(commands.size(), 1U);
  EXPECT_EQ(commands[0].at("cmd"), "start");
  const std::string request_id = commands[0].at("request_id").get<std::string>();
  EXPECT_EQ(panel_.last_command_status(), "start: game_manager: waiting");

  publish_reply(game_manager_, "game_manager", request_id, msg::ReplyResult::kDone);
  EXPECT_EQ(panel_.last_command_status(), "start: done");
}

// Acceptance of #327: without a reply within the reply timeout the panel shows "no reply" and stops waiting.
TEST_F(GamePanelTest, NoReplyWithinTheTimeoutShowsNoReply) {
  msg::CsCommand pause;
  pause.cmd = Command::kPause;
  panel_.send_command(pause);
  loop_.call_every(milliseconds(50), [this] { sender_.check_timeouts(); });  // the app's timer
  run_for(loop_, kPastReplyTimeout);
  EXPECT_EQ(panel_.last_command_status(), "pause: game_manager: no reply");
}

TEST_F(GamePanelTest, RequestIdsAreNewForEveryCommand) {
  msg::CsCommand stop;
  stop.cmd = Command::kStop;
  panel_.send_command(stop);
  panel_.send_command(stop);
  run_for(loop_, kSettle);
  const std::vector<Json> commands = published_commands();
  ASSERT_EQ(commands.size(), 2U);
  EXPECT_NE(commands[0].at("request_id"), commands[1].at("request_id"));
}

TEST_F(GamePanelTest, NothingIsSentWhileTheBusIsNotConnected) {
  fakes::set_broker_up(false);
  run_for(loop_, kSettle);
  msg::CsCommand start;
  start.cmd = Command::kStart;
  panel_.send_command(start);
  EXPECT_TRUE(published_commands().empty());
  EXPECT_EQ(panel_.last_command_status(), "start: not sent, bus not connected");
}

TEST_F(GamePanelTest, ReplayStartsWithFileAndSpeed) {
  panel_.start_replay("game.jsonl", 2.0);
  run_for(loop_, kSettle);
  const std::vector<Json> commands = published_commands();
  ASSERT_EQ(commands.size(), 1U);
  EXPECT_EQ(commands[0].at("cmd"), "replay");
  EXPECT_EQ(commands[0].at("file"), "game.jsonl");
  EXPECT_EQ(commands[0].at("speed"), 2.0);
}

TEST_F(GamePanelTest, WarningsAreLoggedNewestFirst) {
  msg::GameWarning warning;
  warning.kind = msg::WarningKind::kNotMoving;
  warning.intensity_pct = 40.0;
  game_manager_.publish(warning);
  warning.kind = msg::WarningKind::kAwayFromExit;
  game_manager_.publish(warning);
  run_for(loop_, kSettle);

  ASSERT_EQ(panel_.log_lines().size(), 2U);
  EXPECT_NE(panel_.log_lines()[0].find("game/warning: away_from_exit 40%"), std::string::npos);
  EXPECT_NE(panel_.log_lines()[1].find("game/warning: not_moving 40%"), std::string::npos);
}

TEST_F(GamePanelTest, TheLogKeepsAtMostLogMaxLines) {
  const Json warning = message_fields(msg::GameWarning{});
  for (std::size_t index = 0; index < kDefaultLogMaxLines + 5; ++index) {
    panel_.add_log(topics::kGameWarning, warning);
  }
  EXPECT_EQ(panel_.log_lines().size(), kDefaultLogMaxLines);
}

// Seen on the platform laptop on 27 Dec: a long reply ran out of the panel and could not be read.
TEST_F(GamePanelTest, ALongReplyWrapsInsideThePanel) {
  constexpr char kWindow[] = "narrow panel";
  constexpr ImVec2 kWindowSize{360.0F, 600.0F};
  constexpr int kFrames = 3;  // ImGui knows a window's content one frame later
  HeadlessImGui imgui;
  float needed_height = 0.0F;
  float content_width = 0.0F;
  const auto draw_panel = [&] {
    ImGui::SetNextWindowSize(kWindowSize);
    ImGui::Begin(kWindow);
    content_width = ImGui::GetContentRegionAvail().x;
    needed_height = panel_.content_height(content_width);
    panel_.draw();
    ImGui::End();
  };
  msg::CsCommand calibrate;
  calibrate.cmd = Command::kCalibrateCamera;
  panel_.send_command(calibrate);
  run_for(loop_, kSettle);
  imgui.draw_frame(draw_panel);
  const float one_line_height = needed_height;

  publish_reply(vision_, "vision", published_commands().at(0).at("request_id").get<std::string>(),
                msg::ReplyResult::kFailed, "calibrate_camera needs 4 markers, 0 seen");
  for (int frame = 0; frame < kFrames; ++frame) {
    imgui.draw_frame(draw_panel);
  }
  const ImGuiWindow* window = ImGui::FindWindowByName(kWindow);
  ASSERT_NE(window, nullptr);
  EXPECT_LE(window->ContentSize.x, content_width);
  EXPECT_GT(needed_height, one_line_height);
  EXPECT_NEAR(window->ContentSize.y, needed_height, 1.0F);
}

TEST_F(GamePanelTest, ControlsAreTheModeChoiceAndTheButtonsInOrder) {
  EXPECT_EQ(panel_.controls(),
            (std::vector<std::string>{"<select>", "Set mode", "Start", "Pause", "Resume", "Stop", "New game",
                                      "Clear E-stop", "Read maze", "Calibrate camera", "Calibrate glove"}));
}

}  // namespace
}  // namespace ondos::control_station
