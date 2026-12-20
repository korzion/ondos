// The whole page drawn without a window (review of #405, E-R2): a click on the E-stop sends e_stop once, also when a
// floating panel lies over it or a menu or list is open. ImGui runs headless here, as its null backend does: a fixed
// display size, and textures marked as made. The mouse is moved and pressed as the operator's would be.
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>  // FindWindowByName, the open popups and docking requests

#include <algorithm>
#include <functional>
#include <string_view>

#include "app/app.h"
#include "app/theme.h"
#include "app/top_bar.h"
#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr ImVec2 kDisplaySize{1280.0F, 800.0F};
constexpr float kFrameTimeS = 1.0F / 60.0F;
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
constexpr ImVec2 kInWarningCard{-100.0F, 50.0F};  // from the E-stop's top left corner
constexpr float kPixel = 1.0F;
// So short that the Game panel's buttons leave no room for the log.
constexpr ImVec2 kShortDisplaySize{1280.0F, 400.0F};
constexpr std::string_view kLogChildName = "##log_";  // ImGui names a child window "<parent>/<id>_<hash>"
constexpr float kLogMinLines = 5.0F;

// An ImGui context for one test, set up as the null backend of Dear ImGui sets it.
class HeadlessImGui {
 public:
  HeadlessImGui() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
  }
  ~HeadlessImGui() { ImGui::DestroyContext(); }
  HeadlessImGui(const HeadlessImGui&) = delete;
  HeadlessImGui& operator=(const HeadlessImGui&) = delete;
  HeadlessImGui(HeadlessImGui&&) = delete;
  HeadlessImGui& operator=(HeadlessImGui&&) = delete;
};

// The font textures ImGui asked for are "made", as a renderer would make them.
void make_textures(const ImDrawData* draw_data) {
  if (draw_data->Textures == nullptr) {
    return;
  }
  for (ImTextureData* texture : *draw_data->Textures) {
    if (texture->Status == ImTextureStatus_WantDestroy) {
      texture->SetTexID(ImTextureID_Invalid);
      texture->SetStatus(ImTextureStatus_Destroyed);
    } else if (texture->Status != ImTextureStatus_OK) {
      texture->SetStatus(ImTextureStatus_OK);
    }
  }
}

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
  explicit AppFrameTest(ImVec2 display_size = kDisplaySize) : display_size_(display_size) {
    app_.start();
    run_for(loop_, kBusSettle);
    for (int frame = 0; frame < kLayoutFrames; ++frame) {
      draw_frame();
    }
  }

  void draw_frame() {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = display_size_;
    io.DeltaTime = kFrameTimeS;
    ImGui::NewFrame();
    if (draw_before_app_) {
      draw_before_app_();
    }
    app_.draw_frame();
    ImGui::Render();
    make_textures(ImGui::GetDrawData());
  }

  // Moves the mouse there, presses and releases the left button, one frame each, and lets the bus deliver.
  void click(ImVec2 point) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddMousePosEvent(point.x, point.y);
    draw_frame();
    io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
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

  ImVec2 display_size_ = kDisplaySize;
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

// A window that is short from the start, as the app at 1280x800 with the later panels beside Game.
class ShortWindowTest : public AppFrameTest {
 protected:
  ShortWindowTest() : AppFrameTest(kShortDisplaySize) {}
};

// Review of #419: in a short Game panel the buttons left the log 4 px.
TEST_F(ShortWindowTest, TheLogKeepsItsHeightInAShortGamePanel) {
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

}  // namespace
}  // namespace ondos::control_station
