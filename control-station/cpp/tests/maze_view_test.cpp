// MazeView on the fake broker: when a click may send set_target (IF-07), what it sends, and that the target shown is
// the one Vision reports. A real mouse click on the page is in app_frame_test.cpp.
#include "app/maze_view.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "cs_app_test_support.h"
#include "headless_imgui.h"
#include "open_room.h"

namespace ondos::control_station {
namespace {

using msg::State;

constexpr Cell kTarget{1, 2};

class MazeViewTest : public CsAppTest {
 protected:
  void publish_maze(Bus& writer, std::optional<Cell> target_cell = std::nullopt) {
    writer.publish(open_room::maze(target_cell));
    run_for(loop_, kSettle);
  }

  void select(Cell cell) {
    view_.select_target(cell.row, cell.col);
    run_for(loop_, kSettle);
  }

  MazeView view_{app_bus_, sender_, ui_log_};
};

TEST_F(MazeViewTest, ATargetCanBeSelectedInSetupAndReadyOnly) {
  publish_maze(vision_);
  EXPECT_FALSE(view_.can_select_target());  // no game/state yet
  for (const State state : {State::kSetup, State::kReady}) {
    publish_game_state(state);
    EXPECT_TRUE(view_.can_select_target()) << msg::to_string(state);
  }
  for (const State state : {State::kPlaying, State::kPaused, State::kFinished, State::kEStop}) {
    publish_game_state(state);
    EXPECT_FALSE(view_.can_select_target()) << msg::to_string(state);
    select(kTarget);
  }
  EXPECT_TRUE(published_commands().empty());
}

TEST_F(MazeViewTest, SelectingSendsTheCellWithARequestId) {
  publish_maze(vision_);
  publish_game_state(State::kReady);
  select(kTarget);
  const std::vector<Json> commands = published_commands();
  ASSERT_EQ(commands.size(), 1U);
  EXPECT_EQ(commands[0].at("cmd"), "set_target");
  EXPECT_EQ(commands[0].at("target_cell"), (Json{{"row", 1}, {"col", 2}}));
  EXPECT_TRUE(commands[0].at("request_id").is_string());
}

TEST_F(MazeViewTest, NothingIsSentWithoutAMazeOrForACellOutsideIt) {
  publish_game_state(State::kReady);
  select(kTarget);
  publish_maze(vision_);
  select({open_room::kSize, 0});
  select({0, -1});
  EXPECT_TRUE(published_commands().empty());
}

TEST_F(MazeViewTest, AReplayedMazeIsShownButNotClickable) {
  publish_game_state(State::kReady);
  publish_maze(replay_);
  EXPECT_EQ(view_.status_line(), "Target: exit marker");
  select(kTarget);
  EXPECT_TRUE(published_commands().empty());

  publish_maze(vision_);
  EXPECT_TRUE(view_.can_select_target());
}

TEST_F(MazeViewTest, AReplayedGameStateNeverAllowsAClick) {
  publish_maze(vision_);
  msg::GameState state;
  state.state = State::kReady;
  replay_.publish(state);
  run_for(loop_, kSettle);
  EXPECT_FALSE(view_.can_select_target());
}

// #375: the target is drawn from vision/maze.target_cell, not from the operator's own selection.
TEST_F(MazeViewTest, TheTargetShownIsTheOneVisionReports) {
  publish_maze(vision_);
  publish_game_state(State::kReady);
  EXPECT_EQ(view_.status_line(), "Target: exit marker  |  click a cell to select the target");
  select(kTarget);
  EXPECT_EQ(view_.status_line(), "Target: exit marker  |  set_target: vision: waiting");

  const std::string request_id = published_commands().at(0).at("request_id");
  publish_maze(vision_, kTarget);
  publish_reply(vision_, "vision", request_id, msg::ReplyResult::kDone);
  EXPECT_EQ(view_.status_line(), "Target: cell 1,2  |  set_target: done");
}

TEST_F(MazeViewTest, ARejectedTargetShowsTheReason) {
  publish_maze(vision_);
  publish_game_state(State::kReady);
  select(open_room::kStartCell);  // Vision decides, not the app
  ASSERT_EQ(published_commands().size(), 1U);
  publish_reply(vision_, "vision", published_commands()[0].at("request_id"), msg::ReplyResult::kRejected, "start_cell");
  EXPECT_NE(view_.status_line().find("rejected"), std::string::npos) << view_.status_line();
  EXPECT_NE(view_.status_line().find("start_cell"), std::string::npos) << view_.status_line();
}

TEST_F(MazeViewTest, TheAnswerToAClickGoesAwayWithItsMaze) {
  publish_maze(vision_);
  publish_game_state(State::kReady);
  select(kTarget);
  msg::VisionMaze new_maze = open_room::maze();
  new_maze.maze_id = "new-maze";
  vision_.publish(new_maze);
  run_for(loop_, kSettle);
  EXPECT_EQ(view_.status_line(), "Target: exit marker  |  click a cell to select the target");
}

// A click is matched to the cells of the scene, so a new maze must not wait for the next renewal (20 Hz).
TEST_F(MazeViewTest, ANewMazeIsShownInTheNextFrame) {
  HeadlessImGui imgui;
  const auto draw_view = [this, &imgui] {
    imgui.draw_frame([this] {
      ImGui::Begin("Maze");
      view_.draw();
      ImGui::End();
    });
  };
  publish_maze(vision_);
  publish_game_state(State::kReady);
  draw_view();
  ASSERT_TRUE(view_.scene());
  EXPECT_FALSE(view_.scene()->target_cell);

  publish_maze(vision_, kTarget);
  draw_view();
  ASSERT_TRUE(view_.scene());
  EXPECT_EQ(view_.scene()->target_cell, kTarget);

  msg::VisionMaze wrong_walls = open_room::maze();
  wrong_walls.walls.pop_back();
  vision_.publish(wrong_walls);
  run_for(loop_, kSettle);
  draw_view();
  EXPECT_FALSE(view_.scene());
  EXPECT_FALSE(view_.can_select_target());
}

TEST_F(MazeViewTest, WithoutTheBusNothingIsSent) {
  publish_maze(vision_);
  publish_game_state(State::kReady);
  fakes::set_broker_up(false);
  run_for(loop_, kSettle);
  select(kTarget);
  EXPECT_TRUE(published_commands().empty());
  EXPECT_EQ(view_.status_line(), "Target: exit marker  |  set_target: not sent, bus not connected");
}

TEST_F(MazeViewTest, ASelectionIsLoggedAsAClick) {
  const TemporaryFile file("ui_log.jsonl");
  UiLog ui_log{TestLog(file.path())};
  MazeView view(app_bus_, sender_, ui_log);
  publish_maze(vision_);
  publish_game_state(State::kReady);
  view.select_target(kTarget.row, kTarget.col);
  const std::vector<Json> lines = file.json_lines();
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_EQ(lines[0].at("kind"), "click");
  EXPECT_EQ(lines[0].at("command"), "set_target");
}

}  // namespace
}  // namespace ondos::control_station
