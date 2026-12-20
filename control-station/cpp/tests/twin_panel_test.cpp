// Unit tests of TwinPanel and its scene (E.5, E-R6, E-T14 log). The TypeScript app had no unit tests for the Twin;
// these check what the comparison test cannot: the bus, the drawing and the C++-only parts.
#include <gtest/gtest.h>
#include <imgui.h>

#include <cmath>
#include <optional>
#include <string>
#include <vector>

#include "app/test_log.h"
#include "app/twin_panel.h"
#include "app/twin_scene.h"
#include "cs_app_test_support.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::control_station {
namespace {

constexpr double kTolerance = 1e-9;
constexpr double kPi = 3.14159265358979323846;
constexpr ImVec2 kViewMin{10.0F, 20.0F};
constexpr ImVec2 kViewSize{400.0F, 300.0F};

// A 2 x 3 maze of 40 mm cells around the board origin, outer walls only, start in a corner and exit in the other.
msg::VisionMaze small_maze() {
  msg::VisionMaze maze;
  maze.maze_id = "small";
  maze.cell_size_mm = 40.0;
  maze.rows = 2;
  maze.cols = 3;
  maze.origin_x_mm = -60.0;
  maze.origin_y_mm = -40.0;
  maze.walls = {{12, 4, 6}, {9, 1, 3}};
  maze.wall_thickness_mm = 2.0;
  maze.wall_height_mm = 10.0;
  maze.start_cell = Cell{0, 0};
  maze.exit_cell = Cell{1, 2};
  maze.exit_x_mm = 40.0;
  maze.exit_y_mm = 20.0;
  maze.exit_radius_mm = 10.0;
  maze.ball_diameter_mm = 12.7;
  return maze;
}

Json maze_message(const msg::VisionMaze& maze) { return message_fields(maze); }

// ------------------------------------------------------------------ scene

TEST(TwinScene, PositiveTiltXLowersThePlusXSideAndTiltYThePlusYSide) {
  EXPECT_LT(tilted_point({100.0, 0.0, 0.0}, 5.0, 0.0)[2], 0.0);  // D4: the ball rolls to +x
  EXPECT_GT(tilted_point({-100.0, 0.0, 0.0}, 5.0, 0.0)[2], 0.0);
  EXPECT_LT(tilted_point({0.0, 100.0, 0.0}, 0.0, 5.0)[2], 0.0);  // D4: the ball rolls to +y
  const Vec3 level = tilted_point({12.0, -7.0, 3.0}, 0.0, 0.0);
  EXPECT_DOUBLE_EQ(level[0], 12.0);
  EXPECT_DOUBLE_EQ(level[1], -7.0);
  EXPECT_DOUBLE_EQ(level[2], 3.0);
}

TEST(TwinScene, EveryWallOnceAndOuterWallsAreThicker) {
  const TwinMazeParts parts = twin_maze_parts(small_maze());
  // Outer walls: 3 + 3 + 2 + 2; the flags of the inner walls are left out of this maze.
  ASSERT_EQ(parts.walls.size(), 10U);
  for (const TwinBox& wall : parts.walls) {
    EXPECT_TRUE(wall.is_outer);
    EXPECT_DOUBLE_EQ(std::min(wall.size_mm[0], wall.size_mm[1]), 4.0);
  }
}

TEST(TwinScene, TheTargetIsTheSelectedCellOrTheExitMarker) {
  msg::VisionMaze maze = small_maze();
  EXPECT_DOUBLE_EQ(twin_maze_parts(maze).target_mm.x_mm, 40.0);
  maze.target_cell = Cell{0, 1};  // PORTING.md section 8
  const TwinMazeParts parts = twin_maze_parts(maze);
  EXPECT_DOUBLE_EQ(parts.target_mm.x_mm, 0.0);
  EXPECT_DOUBLE_EQ(parts.target_mm.y_mm, -20.0);
  EXPECT_DOUBLE_EQ(parts.target_radius_mm, 10.0);
}

TEST(TwinScene, TheCameraStartsWhereTheExitIsFarAndTheStartNear) {
  msg::VisionMaze maze = small_maze();  // start cell {0, 0}, centre (-40, -20)
  maze.exit_x_mm = -40.0;  // the exit straight +y of the start: the camera stands at the -y side
  maze.exit_y_mm = 20.0;
  EXPECT_DOUBLE_EQ(view_turn_rad(maze), 0.0);
  maze.exit_x_mm = 40.0;  // the exit straight +x of the start: the camera stands at the -x side
  maze.exit_y_mm = -20.0;
  EXPECT_NEAR(view_turn_rad(maze), -kPi / 2.0, kTolerance);
}

TEST(TwinScene, TheViewCentreIsInTheMiddleOfTheView) {
  const TwinCamera camera = default_camera(BoardPoint{5.0, -3.0}, 200.0, 0.0);
  const std::optional<ScreenPoint> centre = project(camera, {5.0, -3.0, 0.0}, kViewMin, kViewSize);
  ASSERT_TRUE(centre.has_value());
  EXPECT_NEAR(centre->position.x, kViewMin.x + kViewSize.x / 2.0F, 1e-3);
  EXPECT_NEAR(centre->position.y, kViewMin.y + kViewSize.y / 2.0F, 1e-3);
  // Seen from the -y side, +x is on the right and the far edge (+y) is higher up.
  EXPECT_GT(project(camera, {50.0, -3.0, 0.0}, kViewMin, kViewSize)->position.x, centre->position.x);
  EXPECT_LT(project(camera, {5.0, 50.0, 0.0}, kViewMin, kViewSize)->position.y, centre->position.y);
  // A point behind the camera is not drawn.
  EXPECT_FALSE(project(camera, {5.0, -2000.0, 3000.0}, kViewMin, kViewSize).has_value());
}

TEST(TwinScene, TheCameraStaysAboveThePlateAndWithinItsZoomLimits) {
  TwinCamera camera = default_camera(BoardPoint{0.0, 0.0}, 200.0, 0.0);
  turn_camera(camera, 0.3, 10.0);
  EXPECT_NEAR(camera.polar_rad, 80.0 * kPi / 180.0, kTolerance);
  EXPECT_NEAR(camera.turn_rad, 0.3, kTolerance);
  turn_camera(camera, 0.0, -10.0);
  EXPECT_GT(camera.polar_rad, 0.0);
  zoom_camera(camera, 100.0);
  EXPECT_DOUBLE_EQ(camera.distance_mm, camera.min_distance_mm);
  zoom_camera(camera, -100.0);
  EXPECT_DOUBLE_EQ(camera.distance_mm, camera.max_distance_mm);
}

TEST(TwinScene, TheOperatorsViewIsKeptForTheSameMazeAndResetForAnother) {
  TwinScene scene;
  msg::VisionMaze maze = small_maze();
  scene.set_maze(maze);
  const double start_turn_rad = scene.camera().turn_rad;
  turn_camera(scene.camera(), 1.0, 0.0);
  scene.set_maze(maze);  // the retained maze again, when the panel opens again
  EXPECT_NEAR(scene.camera().turn_rad, start_turn_rad + 1.0, kTolerance);
  maze.maze_id = "other";
  scene.set_maze(maze);
  EXPECT_NEAR(scene.camera().turn_rad, start_turn_rad, kTolerance);
}

TEST(TwinScene, AStaleViewIsFrozenButOldAiPointsGo) {
  TwinScene scene;
  TwinFrame frame;
  frame.ball_mm = BoardPoint{1.0, 2.0};
  frame.ball_look = BallLook::kNormal;
  frame.tilt_x_deg = 3.0;
  frame.target_points_mm = {BoardPoint{5.0, 5.0}};
  scene.update(frame);
  scene.set_stale(true);
  TwinFrame later = frame;
  later.ball_mm = BoardPoint{9.0, 9.0};
  later.ball_look = BallLook::kStale;
  later.tilt_x_deg = -1.0;
  scene.update(later);
  EXPECT_DOUBLE_EQ(scene.shown().ball_mm->x_mm, 1.0);  // frozen
  EXPECT_DOUBLE_EQ(scene.shown().tilt_x_deg, 3.0);
  EXPECT_EQ(scene.shown().ball_look, BallLook::kStale);  // the look changes
  EXPECT_EQ(scene.shown().target_points_mm.size(), 1U);
  later.target_points_mm.clear();  // IF-06: hidden even while frozen
  scene.update(later);
  EXPECT_TRUE(scene.shown().target_points_mm.empty());
}

// ------------------------------------------------------------------ panel

class TwinPanelTest : public CsAppTest {
 protected:
  void publish_ball(double x_mm, double y_mm, Bus& bus) {
    msg::VisionBall ball;
    ball.x_mm = x_mm;
    ball.y_mm = y_mm;
    ball.is_visible = true;
    bus.publish(ball);
    run_for(loop_, kSettle);
  }

  TemporaryFile log_file_{"twin_log.jsonl"};
  TwinPanel panel_{app_bus_, TestLog(log_file_.path())};
};

TEST_F(TwinPanelTest, ReceivesMessagesOnlyWhileOpen) {
  EXPECT_FALSE(panel_.is_subscribed());
  publish_ball(1.0, 2.0, vision_);
  panel_.on_open();
  EXPECT_TRUE(panel_.is_subscribed());
  vision_.publish(std::string(topics::kVisionMaze), maze_message(small_maze()));
  publish_ball(3.0, 4.0, vision_);
  panel_.run_frame();
  ASSERT_TRUE(panel_.built_frame().ball_mm.has_value());
  EXPECT_DOUBLE_EQ(panel_.built_frame().ball_mm->x_mm, 3.0);
  panel_.on_close();
  EXPECT_FALSE(panel_.is_subscribed());
  publish_ball(5.0, 6.0, vision_);  // not received
  panel_.run_frame();
  EXPECT_DOUBLE_EQ(panel_.built_frame().ball_mm->x_mm, 3.0);
}

TEST_F(TwinPanelTest, ShowsTheReplayedGame) {
  panel_.on_open();
  replay_.publish(std::string(topics::kVisionMaze), maze_message(small_maze()));
  publish_ball(7.0, 8.0, replay_);  // writer replay (E-T9)
  panel_.run_frame();
  ASSERT_TRUE(panel_.built_frame().ball_mm.has_value());
  EXPECT_DOUBLE_EQ(panel_.built_frame().ball_mm->y_mm, 8.0);
}

TEST_F(TwinPanelTest, EveryFrameIsLoggedWithTheSendTimesOfItsNewMessages) {
  panel_.on_open();
  publish_ball(1.0, 1.0, vision_);
  publish_ball(2.0, 2.0, vision_);
  panel_.run_frame();
  panel_.run_frame();
  const std::vector<Json> lines = log_file_.json_lines();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0].at("sent_s").size(), 2U);  // both messages, not only the latest
  EXPECT_TRUE(lines[1].at("sent_s").empty());
  EXPECT_GE(lines[0].at("drawn_s").get<double>(), lines[0].at("sent_s").at(1).get<double>());
}

TEST_F(TwinPanelTest, MessagesThatCameWhileHiddenAreNotCountedAsDrawn) {
  panel_.on_open();
  publish_ball(1.0, 1.0, vision_);
  panel_.on_hidden();
  panel_.run_frame();
  const std::vector<Json> lines = log_file_.json_lines();
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_TRUE(lines[0].at("sent_s").empty());
  EXPECT_DOUBLE_EQ(panel_.built_frame().tilt_x_deg, 0.0);
}

TEST_F(TwinPanelTest, TheScreenLineGivesTheRefreshRate) {
  panel_.log_display(144.0);
  const std::vector<Json> lines = log_file_.json_lines();
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_DOUBLE_EQ(lines[0].at("display_hz").get<double>(), 144.0);
  EXPECT_TRUE(lines[0].contains("t_s"));
}

TEST_F(TwinPanelTest, NumbersShowTheBallPositionAndTheTiltAsRollAndPitch) {
  panel_.on_open();
  vision_.publish(std::string(topics::kVisionMaze), maze_message(small_maze()));
  publish_ball(12.34, -5.0, vision_);
  msg::PlatformState platform;
  platform.tilt_x_deg = 1.24;
  platform.tilt_y_deg = -0.5;
  bridge_.publish(platform);
  run_for(loop_, kSettle);
  panel_.run_frame();
  EXPECT_EQ(panel_.numbers_text(),
            "Ball x 12.3 mm, y -5.0 mm   Tilt roll 1.2\xc2\xb0, pitch -0.5\xc2\xb0");
}

TEST_F(TwinPanelTest, WithoutABallTheNumbersSayItIsMissing) {
  panel_.on_open();
  panel_.run_frame();
  EXPECT_EQ(panel_.numbers_text(), "Ball x -, y -   Tilt roll 0.0\xc2\xb0, pitch 0.0\xc2\xb0");
  EXPECT_EQ(panel_.status_text(), "No maze\nStale data: vision/ball, platform/state");
}

// ------------------------------------------------------------------ drawing, headless

class HeadlessFrame {
 public:
  HeadlessFrame() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = ImVec2{800.0F, 600.0F};
    io.DeltaTime = 1.0F / 60.0F;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
  }
  ~HeadlessFrame() { ImGui::DestroyContext(); }
  HeadlessFrame(const HeadlessFrame&) = delete;
  HeadlessFrame& operator=(const HeadlessFrame&) = delete;
  HeadlessFrame(HeadlessFrame&&) = delete;
  HeadlessFrame& operator=(HeadlessFrame&&) = delete;

  // One frame with the panel in a window; the number of triangle corners the window drew.
  int draw(TwinPanel& panel) {
    ImGui::NewFrame();
    ImGui::SetNextWindowPos(ImVec2{0.0F, 0.0F});
    ImGui::SetNextWindowSize(ImVec2{640.0F, 480.0F});
    ImGui::Begin("Twin");
    panel.draw();
    const int corners = ImGui::GetWindowDrawList()->VtxBuffer.Size;
    ImGui::End();
    ImGui::Render();
    make_textures();
    return corners;
  }

 private:
  static void make_textures() {
    const ImDrawData* draw_data = ImGui::GetDrawData();
    if (draw_data->Textures == nullptr) {
      return;
    }
    for (ImTextureData* texture : *draw_data->Textures) {
      if (texture->Status == ImTextureStatus_WantDestroy) {
        texture->SetTexID(ImTextureID_Invalid);
        texture->SetStatus(ImTextureStatus_Destroyed);
      } else if (texture->Status != ImTextureStatus_OK) {
        texture->SetTexID(static_cast<ImTextureID>(1));
        texture->SetStatus(ImTextureStatus_OK);
      }
    }
  }
};

TEST_F(TwinPanelTest, DrawsTheSceneWithAMazeAndABallInsideItsWindow) {
  HeadlessFrame frame;
  panel_.on_open();
  const int empty_corners = frame.draw(panel_);  // no maze: the background and the texts
  vision_.publish(std::string(topics::kVisionMaze), maze_message(small_maze()));
  publish_ball(0.0, 0.0, vision_);
  frame.draw(panel_);
  const int scene_corners = frame.draw(panel_);
  EXPECT_GT(scene_corners, empty_corners + 100);  // plate, walls, marker and ball
  EXPECT_EQ(log_file_.json_lines().size(), 3U);  // one log line per drawn frame
}

}  // namespace
}  // namespace ondos::control_station
