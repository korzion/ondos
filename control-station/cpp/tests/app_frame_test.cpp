// The whole page drawn without a window (review of #405, E-R2): a click on the E-stop sends e_stop once, also when a
// floating panel lies over it or a menu or list is open, and a click on a cell of the maze sends set_target (#328).
// ImGui runs headless (headless_imgui.h). The mouse is moved and pressed as the operator's would be.
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>  // FindWindowByName, the open popups and docking requests

#include <algorithm>
#include <functional>
#include <limits>
#include <string_view>

#include "app/app.h"
#include "app/close_question.h"
#include "app/theme.h"
#include "app/top_bar.h"
#include "app/widgets.h"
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
constexpr ImVec2 kPanelOverlap{100.0F, 10.0F};  // the panel's corner above and left of the E-stop's top left corner
constexpr ImVec2 kPanelSize{600.0F, 400.0F};   // wider and taller than the E-stop, so it covers all of it
constexpr ImVec2 kBesideEStop{-50.0F, 50.0F};  // a point of the panel left of the E-stop's top left corner
constexpr char kListId[] = "##list_elsewhere";
constexpr ImVec2 kListPlace{100.0F, 600.0F};  // far from the E-stop
constexpr char kMenuOverId[] = "##menu_over_e_stop";
constexpr char kTopBarWindow[] = "##top_bar";
// Longer than the E-stop's confirm timeout (1 s), so "E-stop not confirmed", the longest warning, is on.
constexpr milliseconds kEStopUnconfirmed{1100};
constexpr ImVec2 kInWarningCard{-100.0F, 20.0F};  // in the warnings, from the E-stop's top left corner
constexpr float kPixel = 1.0F;
constexpr float kInButton = 10.0F;  // from a button's corner into it
// So short that the Log panel at the bottom of the page is low.
constexpr ImVec2 kShortDisplaySize{1280.0F, 400.0F};
constexpr std::string_view kLogChildName = "##log_";  // ImGui names a child window "<parent>/<id>_<hash>"
constexpr float kLogMinLines = 5.0F;

constexpr char kMazeWindow[] = "Maze";
constexpr char kPlotsWindow[] = "Plots";
constexpr char kGamePanelWindow[] = "Game";
constexpr char kLogWindow[] = "Log";
constexpr char kReplayWindow[] = "Replay";
constexpr std::string_view kGameContentName = "Game/##content_";  // ImGui's name of the region that scrolls
constexpr std::string_view kStatusContentName = "Status/##content_";
// A laptop of 1920x1080 at 150 %, without the title bar and the task bar.
constexpr float kLaptopScale = 1.5F;
constexpr float kWarningCardHeight = 40.0F;  // of the top bar's warnings (kTagHeight in top_bar.cpp)
constexpr ImVec2 kLaptopDisplaySize{1920.0F, 963.0F};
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
  explicit AppFrameTest(ImVec2 display_size = kTestDisplaySize) : display_size_(display_size) {
    app_.start();
    run_for(loop_, kBusSettle);
    for (int frame = 0; frame < kLayoutFrames; ++frame) {
      draw_frame();
    }
  }

  void draw_frame() {
    imgui_.draw_frame(
        [this] {
          if (draw_before_app_) {
            draw_before_app_();
          }
          app_.draw_frame();
        },
        display_size_);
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
  static ImVec2 e_stop_corner() { return window_named(kEStopWindow)->Pos; }

  static int e_stop_commands() {
    const std::vector<fakes::PublishedMessage> published = fakes::published();
    return static_cast<int>(
        std::count_if(published.begin(), published.end(), [](const fakes::PublishedMessage& message) {
          return message.topic == topics::kCsCommand && message.message.at("cmd") == "e_stop";
        }));
  }

  // The right edge of what the top bar draws on its page: each vertex as far as its draw command's clip rectangle.
  // The page itself, the window's background, is left out.
  static float top_bar_right_edge() {
    const ImDrawList* draw_list = window_named(kTopBarWindow)->DrawList;
    const ImU32 page = ImGui::GetColorU32(ImGuiCol_WindowBg);
    float right = 0.0F;
    for (const ImDrawCmd& command : draw_list->CmdBuffer) {
      for (unsigned int index = 0; index < command.ElemCount; ++index) {
        const ImDrawIdx vertex = draw_list->IdxBuffer[static_cast<int>(command.IdxOffset + index)];
        const ImDrawVert& point = draw_list->VtxBuffer[static_cast<int>(command.VtxOffset + vertex)];
        if (point.col != page) {
          right = std::max(right, std::min(point.pos.x, command.ClipRect.z));
        }
      }
    }
    return right;
  }

  // The height of the E-stop's reply beside the warning tag: the ordinary text right of everything amber. 0 without it.
  static float reply_height() {
    const ImDrawList* draw_list = window_named(kTopBarWindow)->DrawList;
    const ImU32 amber = ImGui::GetColorU32(theme::kWarn);
    const ImU32 text = ImGui::GetColorU32(theme::kText);
    float tag_right = 0.0F;
    for (const ImDrawVert& point : draw_list->VtxBuffer) {
      tag_right = point.col == amber ? std::max(tag_right, point.pos.x) : tag_right;
    }
    EXPECT_GT(tag_right, 0.0F);
    float top = std::numeric_limits<float>::max();
    float bottom = 0.0F;
    for (const ImDrawVert& point : draw_list->VtxBuffer) {
      if (point.col == text && point.pos.x > tag_right) {
        top = std::min(top, point.pos.y);
        bottom = std::max(bottom, point.pos.y);
      }
    }
    return std::max(0.0F, bottom - top);
  }

  // The region a panel's content scrolls in; its name begins with name.
  static const ImGuiWindow* content_window(std::string_view name) {
    for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
      if (std::string_view(window->Name).find(name) == 0) {
        return window;
      }
    }
    ADD_FAILURE() << "no window " << name;
    return nullptr;
  }

  // How far the content of the Game panel can be scrolled: 0 when all of it is shown.
  static float hidden_game_height() {
    const ImGuiWindow* content = content_window(kGameContentName);
    return content == nullptr ? 0.0F : content->ScrollMax.y;
  }

  ImVec2 display_size_;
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
  const ImVec2 corner = e_stop_corner();
  ImGui::SetWindowPos(status, {corner.x - kPanelOverlap.x, corner.y - kPanelOverlap.y});
  ImGui::SetWindowSize(status, kPanelSize);
  draw_frame();
  const ImVec2 in_panel{corner.x + kBesideEStop.x, corner.y + kBesideEStop.y};
  ASSERT_TRUE(covers(*status, in_panel));
  click(in_panel);  // the operator works in the panel, which comes to the front
  ASSERT_TRUE(covers(*status, e_stop));
  ASSERT_EQ(e_stop_commands(), 0);

  click(e_stop);
  EXPECT_EQ(e_stop_commands(), 1);
}

// The review note on #405: the open View menu covered the Game label. In the design of #327 the E-stop is on the
// right, away from the menu.
TEST_F(AppFrameTest, TheOpenViewMenuLeavesTheEStopClear) {
  const ImGuiWindow* menu_bar = window_named(kMenuBarWindow);
  click({menu_bar->Pos.x + kViewMenuOffsetX, center_of(*menu_bar).y});
  ASSERT_EQ(open_popup_count(), 1);
  const ImGuiWindow* view_menu = ImGui::GetCurrentContext()->OpenPopupStack[0].Window;
  ASSERT_NE(view_menu, nullptr);
  EXPECT_FALSE(view_menu->Rect().Overlaps(window_named(kEStopWindow)->Rect()));
}

TEST_F(AppFrameTest, TheFirstClickReachesTheEStopWhileAMenuIsOverIt) {
  bool is_opened = false;
  draw_before_app_ = [&is_opened] {
    if (!is_opened) {
      ImGui::OpenPopup(kMenuOverId);
      is_opened = true;
    }
    const ImGuiWindow* e_stop = ImGui::FindWindowByName(kEStopWindow);
    ImGui::SetNextWindowPos({e_stop->Pos.x - kPanelOverlap.x, e_stop->Pos.y - kPanelOverlap.y});
    ImGui::SetNextWindowSize(kPanelSize);
    if (ImGui::BeginPopup(kMenuOverId)) {
      ImGui::TextUnformatted("a menu");
      ImGui::EndPopup();
    }
  };
  draw_frame();
  ASSERT_EQ(open_popup_count(), 1);
  const ImVec2 e_stop = e_stop_center();
  ASSERT_TRUE(covers(*ImGui::GetCurrentContext()->OpenPopupStack[0].Window, e_stop));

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

// Review of #419: a long warning ran under the E-STOP, and showed through it while it was pale.
TEST_F(AppFrameTest, TheLongestWarningStaysInItsCard) {
  click(e_stop_center());
  run_for(loop_, kEStopUnconfirmed);
  draw_frame();  // "E-stop not confirmed: use the E-stop button", the first of several warnings, and the reply

  EXPECT_LE(top_bar_right_edge(), e_stop_corner().x - theme::kGap + kPixel);
}

// Review of #448: in a narrow bar the reply was wrapped into more lines than the bar shows. All its lines are drawn, or
// it is left to the pop-up.
TEST_F(AppFrameTest, TheEStopReplyIsShownWholeOrLeftOut) {
  click(e_stop_center());
  run_for(loop_, kEStopUnconfirmed);
  bool is_ever_shown = false;
  bool is_ever_wrapped = false;
  bool is_ever_left_out = false;
  for (const float width : {1024.0F, 1280.0F, 1600.0F, 1920.0F, 2560.0F}) {
    display_size_.x = width;
    draw_frame();
    draw_frame();
    const float height = reply_height();
    EXPECT_LE(height, kWarningCardHeight) << "at a width of " << width;
    is_ever_wrapped = is_ever_wrapped || height > theme::kBodySize;
    is_ever_shown = is_ever_shown || height > 0.0F;
    is_ever_left_out = is_ever_left_out || height == 0.0F;
  }
  EXPECT_TRUE(is_ever_shown);
  EXPECT_TRUE(is_ever_wrapped);
  EXPECT_TRUE(is_ever_left_out);
}

// Review of #419: the pop-up took the top bar's padding (16, 0), so its first and last lines were cut.
TEST_F(AppFrameTest, TheWarningsPopUpHasThePopUpPadding) {
  click(e_stop_center());  // the E-stop's reply is something to show
  const ImVec2 corner = e_stop_corner();
  click({corner.x + kInWarningCard.x, corner.y + kInWarningCard.y});
  ASSERT_EQ(open_popup_count(), 1);

  const ImGuiWindow* popup = ImGui::GetCurrentContext()->OpenPopupStack.back().Window;
  ASSERT_NE(popup, nullptr);
  EXPECT_EQ(popup->WindowPadding.y, ImGui::GetStyle().WindowPadding.y);
}

TEST_F(AppFrameTest, WithoutAGameTheAppClosesAtOnce) {
  EXPECT_FALSE(app_.is_close_confirmed());
  app_.request_close();
  EXPECT_TRUE(app_.is_close_confirmed());
}

// Closing the app stops the station, so during a game the operator is asked first.
class CloseQuestionTest : public AppFrameTest {
 protected:
  CloseQuestionTest() {
    game_manager_.connect();
    run_for(loop_, kSettle);
  }

  void publish_state(msg::State state) {
    msg::GameState message;
    message.state = state;
    game_manager_.publish(message);
    run_for(loop_, kSettle);
  }

  // Presses the window's close button.
  void ask() {
    app_.request_close();
    for (int frame = 0; frame < kLayoutFrames; ++frame) {
      draw_frame();  // the question takes the size of its text
    }
  }

 private:
  Bus game_manager_{loop_, "game_manager"};
};

TEST_F(CloseQuestionTest, APausedGameAsksToo) {
  publish_state(msg::State::kPaused);
  ask();
  EXPECT_TRUE(app_.is_close_question_open());
  EXPECT_FALSE(app_.is_close_confirmed());
}

// The game may go on without the app's connection, so the last known state counts.
TEST_F(CloseQuestionTest, AGameIsNotForgottenWhenTheBusIsLost) {
  publish_state(msg::State::kPlaying);
  fakes::set_broker_up(false);
  run_for(loop_, kBusSettle);
  ask();
  EXPECT_TRUE(app_.is_close_question_open());
  EXPECT_FALSE(app_.is_close_confirmed());
}

TEST_F(CloseQuestionTest, TheQuestionGoesAwayWhenTheGameEnds) {
  for (const msg::State end : {msg::State::kFinished, msg::State::kEStop}) {
    publish_state(msg::State::kPlaying);
    ask();
    ASSERT_TRUE(app_.is_close_question_open());
    publish_state(end);
    draw_frame();
    EXPECT_FALSE(app_.is_close_question_open()) << msg::to_string(end);
    EXPECT_FALSE(app_.is_close_confirmed()) << msg::to_string(end);  // the operator did not answer
  }
}

// The E-stop works while the question is open (E-R2).
TEST_F(CloseQuestionTest, DuringAGameTheOperatorIsAskedBeforeTheAppCloses) {
  publish_state(msg::State::kPlaying);
  // The buttons stand side by side at the bottom left of the question.
  const auto keep_open_button = [] {
    const ImGuiWindow* question = window_named(kCloseQuestionWindow);
    return ImVec2{question->DC.CursorStartPos.x + kInButton, question->DC.CursorMaxPos.y - kInButton};
  };
  ask();
  EXPECT_FALSE(app_.is_close_confirmed());
  click(e_stop_center());
  EXPECT_EQ(e_stop_commands(), 1);

  click(keep_open_button());
  draw_frame();
  EXPECT_FALSE(window_named(kCloseQuestionWindow)->Active);
  EXPECT_FALSE(app_.is_close_confirmed());

  ask();
  ImVec2 stop_button = keep_open_button();
  stop_button.x += action_button_width("Keep open") + ImGui::GetStyle().ItemSpacing.x;
  click(stop_button);
  EXPECT_TRUE(app_.is_close_confirmed());
}

// A window that is short from the start.
class ShortWindowTest : public AppFrameTest {
 protected:
  ShortWindowTest() : AppFrameTest(kShortDisplaySize) {}
};

// Review of #419: in a short Game panel the buttons left the log 4 px. The log has its own panel now; it still keeps
// room for its lines.
TEST_F(ShortWindowTest, TheLogKeepsItsHeightInAShortWindow) {
  const ImGuiWindow* log = nullptr;
  for (const ImGuiWindow* window : ImGui::GetCurrentContext()->Windows) {
    if (std::string_view(window->Name).find(kLogChildName) != std::string_view::npos) {
      log = window;
    }
  }
  ASSERT_NE(log, nullptr);
  // The log's lines are 20 px (the test has no fonts, so ImGui's font at the log's size) plus 4 px of spacing.
  EXPECT_GE(log->Size.y, (theme::kLogSize + 4.0F) * kLogMinLines);
}

// The default layout of the redesign of #327: Game in the left column, then MazeView, then Plots, all shown; the Log
// under MazeView and Plots.
TEST_F(AppFrameTest, GameMazeAndPlotsAreShownInTheirOwnColumns) {
  const ImGuiWindow* maze = window_named(kMazeWindow);
  const ImGuiWindow* game = window_named(kGamePanelWindow);
  const ImGuiWindow* plots = window_named(kPlotsWindow);
  const ImGuiWindow* log = window_named(kLogWindow);
  EXPECT_TRUE(maze->DockTabIsVisible);
  EXPECT_TRUE(plots->DockTabIsVisible);
  EXPECT_TRUE(log->DockTabIsVisible);
  EXPECT_LT(game->Pos.x, maze->Pos.x);
  EXPECT_LT(maze->Pos.x, plots->Pos.x);
  EXPECT_GE(log->Pos.y, maze->Pos.y + maze->Size.y);
  EXPECT_GE(log->Pos.y, plots->Pos.y + plots->Size.y);
}

// ReplayController is a tab behind the Log, so the other panels stay in view during a replay (#331).
TEST_F(AppFrameTest, ReplayIsATabBehindTheLog) {
  const ImGuiWindow* log = window_named(kLogWindow);
  const ImGuiWindow* replay = window_named(kReplayWindow);
  EXPECT_EQ(replay->DockId, log->DockId);
  EXPECT_TRUE(log->DockTabIsVisible);
  EXPECT_FALSE(replay->DockTabIsVisible);
}

// Review of #448: "Calibrate glove", the last button, had to be scrolled to in a small window.
TEST_F(AppFrameTest, EveryGameButtonIsShownWithoutScrolling) {
  theme::apply_style(1.0F);  // the app's padding and spacing, not ImGui's smaller ones
  for (const ImVec2 size : {ImVec2{1280.0F, 800.0F}, ImVec2{1024.0F, 700.0F}, ImVec2{1920.0F, 1080.0F}}) {
    display_size_ = size;
    for (int frame = 0; frame < kLayoutFrames; ++frame) {
      draw_frame();
    }
    EXPECT_EQ(hidden_game_height(), 0.0F) << size.x << " x " << size.y;
  }
}

// Review of #448: at 1920 x 963 and 150 % the Game panel left Status no room for a line.
TEST_F(AppFrameTest, StatusShowsALineInALowWindow) {
  theme::apply_style(kLaptopScale);
  display_size_ = kLaptopDisplaySize;
  for (int frame = 0; frame < kLayoutFrames; ++frame) {
    draw_frame();
  }
  const float hidden_height = hidden_game_height();
  const ImGuiWindow* status = content_window(kStatusContentName);
  const float shown_height = status == nullptr ? 0.0F : status->InnerRect.GetHeight();
  const float line_height = theme::scaled(theme::kBodySize);
  theme::apply_style(1.0F);  // the scale outlives this test
  EXPECT_GE(shown_height, line_height);
  EXPECT_EQ(hidden_height, 0.0F);
}

// The app's window moves to a screen with another display scale while it runs.
TEST_F(AppFrameTest, TheLayoutFollowsANewDisplayScale) {
  const float width_before = window_named(kGamePanelWindow)->Size.x;
  theme::apply_style(kLaptopScale);
  display_size_ = kLaptopDisplaySize;
  for (int frame = 0; frame < kLayoutFrames; ++frame) {
    draw_frame();
  }
  const float width_after = window_named(kGamePanelWindow)->Size.x;
  const float hidden_height = hidden_game_height();
  theme::apply_style(1.0F);  // the scale outlives this test
  EXPECT_NEAR(width_after, width_before * kLaptopScale, theme::kGap);  // the gaps between panels are not the same
  EXPECT_EQ(hidden_height, 0.0F);
}

// The Plots slot takes a change of the window's size, so a smaller window never squeezes the Game panel.
TEST_F(AppFrameTest, TheCentralNodeIsTheSlotOfPlots) {
  const ImGuiDockNode* plots_slot = window_named(kPlotsWindow)->DockNode;
  ASSERT_NE(plots_slot, nullptr);
  EXPECT_TRUE(plots_slot->IsCentralNode());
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
