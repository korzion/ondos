// The whole page drawn without a window (review of #405, E-R2): a click on the E-stop sends e_stop once, also when a
// floating panel lies over it or a menu or list is open, and a click on a cell of the maze sends set_target (#328).
// ImGui runs headless (headless_imgui.h). The mouse is moved and pressed as the operator's would be.
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>  // FindWindowByName, the open popups and docking requests

#include <algorithm>
#include <functional>

#include "app/app.h"
#include "app/top_bar.h"
#include "cs_app_test_support.h"
#include "headless_imgui.h"
#include "open_room.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

// Longer than the app's bus status check (250 ms), so the E-stop is enabled.
constexpr milliseconds kBusSettle{300};
constexpr milliseconds kSettle{10};
// The first frames build the default layout and size the windows.
constexpr int kLayoutFrames = 3;

constexpr char kMenuBarWindow[] = "##MainMenuBar";  // ImGui's name for BeginMainMenuBar()
constexpr float kViewMenuOffsetX = 20.0F;  // inside the word "View", the first menu of the bar
constexpr char kStatusPanelTitle[] = "Status";
constexpr ImVec2 kPanelOverlap{10.0F, 10.0F};  // the panel's corner above and left of the E-stop
constexpr ImVec2 kInsidePanel{200.0F, 150.0F};  // a point of the panel away from the E-stop
constexpr char kListId[] = "##list_elsewhere";
constexpr ImVec2 kListPlace{1000.0F, 600.0F};  // far from the E-stop

constexpr char kMazeWindow[] = "Maze";
constexpr char kPlotsWindow[] = "Plots";
// From the centre of the 3 x 3 maze to the middle of a corner cell, as a part of the height of the panel.
constexpr float kCornerCellOffset = 0.25F;

ImGuiWindow* window_named(const char* name) {
  ImGuiWindow* window = ImGui::FindWindowByName(name);
  EXPECT_NE(window, nullptr) << name;
  return window;
}

ImVec2 center_of(const ImGuiWindow& window) {
  return {window.Pos.x + window.Size.x / 2.0F, window.Pos.y + window.Size.y / 2.0F};
}

bool covers(const ImGuiWindow& window, ImVec2 point) { return window.Rect().Contains(point); }

int open_popup_count() { return ImGui::GetCurrentContext()->OpenPopupStack.Size; }

class AppFrameTest : public ::testing::Test {
 protected:
  AppFrameTest() {
    app_.start();
    run_for(loop_, kBusSettle);
    for (int frame = 0; frame < kLayoutFrames; ++frame) {
      draw_frame();
    }
  }

  void draw_frame() {
    imgui_.draw_frame([this] {
      if (draw_before_app_) {
        draw_before_app_();
      }
      app_.draw_frame();
    });
  }

  // Moves the mouse there, presses and releases the left button, one frame each, and lets the bus deliver.
  void click(ImVec2 point) { drag(point, point); }

  // Presses the left button at one point and releases it at another.
  void drag(ImVec2 from, ImVec2 to) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(from.x, from.y);
    draw_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
    draw_frame();
    io.AddMousePosEvent(to.x, to.y);
    draw_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
    draw_frame();
    run_for(loop_, kSettle);
  }

  static ImVec2 e_stop_center() { return center_of(*window_named(kEStopWindow)); }

  static int e_stop_commands() {
    const std::vector<fakes::PublishedMessage> published = fakes::published();
    return static_cast<int>(
        std::count_if(published.begin(), published.end(), [](const fakes::PublishedMessage& message) {
          return message.topic == topics::kCsCommand && message.message.at("cmd") == "e_stop";
        }));
  }

  FakeBrokerReset reset_;
  HeadlessImGui imgui_;
  EventLoop loop_;
  Bus bus_{loop_, std::string(kCsAppProgram)};
  App app_{loop_, bus_};
  std::function<void()> draw_before_app_;  // a window of the test, drawn in every frame before the page
};

TEST_F(AppFrameTest, AClickOnTheEStopSendsItOnce) {
  click(e_stop_center());
  EXPECT_EQ(e_stop_commands(), 1);
}

TEST_F(AppFrameTest, TheEStopIsInFrontOfAFloatingPanelOverIt) {
  ImGuiWindow* status = window_named(kStatusPanelTitle);
  ImGui::DockContextQueueUndockWindow(ImGui::GetCurrentContext(), status);
  draw_frame();
  ASSERT_FALSE(status->DockIsActive);
  const ImVec2 e_stop = e_stop_center();
  ImGui::SetWindowPos(status, {e_stop.x - kPanelOverlap.x, e_stop.y - kPanelOverlap.y});
  draw_frame();
  click({status->Pos.x + kInsidePanel.x, status->Pos.y + kInsidePanel.y});  // the operator works in the panel
  ASSERT_TRUE(covers(*status, e_stop));
  ASSERT_EQ(e_stop_commands(), 0);

  click(e_stop);
  EXPECT_EQ(e_stop_commands(), 1);
}

TEST_F(AppFrameTest, TheFirstClickReachesTheEStopWhileTheViewMenuIsOverIt) {
  const ImGuiWindow* menu_bar = window_named(kMenuBarWindow);
  click({menu_bar->Pos.x + kViewMenuOffsetX, center_of(*menu_bar).y});
  ASSERT_EQ(open_popup_count(), 1);
  const ImGuiWindow* view_menu = ImGui::GetCurrentContext()->OpenPopupStack[0].Window;
  ASSERT_NE(view_menu, nullptr);
  const ImVec2 e_stop = e_stop_center();
  ASSERT_TRUE(covers(*view_menu, e_stop));

  click(e_stop);
  EXPECT_EQ(e_stop_commands(), 1);
  EXPECT_EQ(open_popup_count(), 0);  // the same click closed the menu
}

TEST_F(AppFrameTest, TheFirstClickReachesTheEStopWhileAListIsOpenElsewhere) {
  bool is_opened = false;
  draw_before_app_ = [&is_opened] {
    if (!is_opened) {
      ImGui::OpenPopup(kListId);  // as the mode list opens its popup
      is_opened = true;
    }
    ImGui::SetNextWindowPos(kListPlace);
    if (ImGui::BeginPopup(kListId)) {
      ImGui::TextUnformatted("a list");
      ImGui::EndPopup();
    }
  };
  draw_frame();
  ASSERT_EQ(open_popup_count(), 1);

  click(e_stop_center());
  EXPECT_EQ(e_stop_commands(), 1);
  EXPECT_EQ(open_popup_count(), 0);
}

TEST_F(AppFrameTest, PlotsIsATabNextToTheMazeThatIsShownFirst) {
  const ImGuiWindow* maze = window_named(kMazeWindow);
  const ImGuiWindow* plots = window_named(kPlotsWindow);
  EXPECT_EQ(plots->DockId, maze->DockId);
  EXPECT_TRUE(maze->DockTabIsVisible);
  EXPECT_FALSE(plots->DockTabIsVisible);
}

// The maze of open_room.h on the page in the state ready.
class MazeClickTest : public AppFrameTest {
 protected:
  MazeClickTest() {
    vision_.connect();
    game_manager_.connect();
    run_for(loop_, kSettle);
    vision_.publish(open_room::maze());
    publish_state(msg::State::kReady);
    draw_frame();
  }

  void publish_state(msg::State state) {
    msg::GameState message;
    message.state = state;
    game_manager_.publish(message);
    run_for(loop_, kSettle);
  }

  static ImVec2 maze_center() { return center_of(*window_named(kMazeWindow)); }

  // The far left corner cell (2, 0): north is up.
  static ImVec2 far_left_cell() {
    const float offset = window_named(kMazeWindow)->Size.y * kCornerCellOffset;
    return {maze_center().x - offset, maze_center().y - offset};
  }

  static std::vector<Json> selected_cells() {
    std::vector<Json> cells;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic == topics::kCsCommand && published.message.at("cmd") == "set_target") {
        cells.push_back(published.message.at("target_cell"));
      }
    }
    return cells;
  }

  Bus vision_{loop_, "vision"};
  Bus game_manager_{loop_, "game_manager"};
};

TEST_F(MazeClickTest, AClickOnACellSelectsItOnce) {
  click(maze_center());
  EXPECT_EQ(selected_cells(), (std::vector<Json>{{{"row", 1}, {"col", 1}}}));
  click(far_left_cell());
  EXPECT_EQ(selected_cells().back(), (Json{{"row", 2}, {"col", 0}}));
  EXPECT_EQ(selected_cells().size(), 2U);
}

TEST_F(MazeClickTest, PressingOnOneCellAndReleasingOnAnotherSelectsNothing) {
  drag(maze_center(), far_left_cell());
  EXPECT_TRUE(selected_cells().empty());
}

TEST_F(MazeClickTest, AClickWhilePlayingSelectsNothing) {
  publish_state(msg::State::kPlaying);
  click(maze_center());
  EXPECT_TRUE(selected_cells().empty());
}

}  // namespace
}  // namespace ondos::control_station
