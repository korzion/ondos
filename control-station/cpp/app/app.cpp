#include "app/app.h"

#include <imgui.h>
#include <imgui_internal.h>  // DockBuilder, BeginViewportSideBar and BringWindowToDisplayFront

#include <chrono>
#include <optional>

#include "app/draw_log.h"
#include "app/test_log.h"
#include "app/theme.h"
#include "app/widgets.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "ondos/variable_rules.h"

namespace ondos::control_station {
namespace {

constexpr char kGamePanelTitle[] = "Game";
constexpr char kStatusPanelTitle[] = "Status";
constexpr char kMazeViewTitle[] = "Maze";
constexpr char kPlotsPanelTitle[] = "Plots";
constexpr char kCameraPanelTitle[] = "Camera";
constexpr char kVariablesPanelTitle[] = "Variables";
constexpr char kTopicHealthTitle[] = "TopicHealth";

constexpr char kAppVariablesKey[] = "cs";
constexpr char kHealthCheckRateVariable[] = "health_check_rate_hz";

constexpr char kViewMenu[] = "View";
constexpr char kResetLayoutItem[] = "Reset layout";
constexpr char kTopBarWindow[] = "##top_bar";
constexpr char kDockHostWindow[] = "##dock_host";
constexpr char kDockspaceName[] = "ondos_dockspace";

constexpr ImGuiWindowFlags kTopBarFlags =
    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;
// The window that holds the dockspace: the page itself, behind every panel.
constexpr ImGuiWindowFlags kDockHostFlags =
    ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoDocking |
    ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoNavFocus | ImGuiWindowFlags_NoSavedSettings |
    ImGuiWindowFlags_NoScrollWithMouse;
constexpr int kPageStyleVars = 2;  // padding and border of the top bar and the dock host
// A panel's window only holds its frame and the region its content scrolls in.
constexpr ImGuiWindowFlags kPanelFlags = ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
constexpr char kPanelContentId[] = "##content";
constexpr int kMenuBarStyleVars = 2;  // window and frame border

// Default layout of the design on #327, three columns, with the prototype's sizes. Left: MazeView over
// ReplayController (#328, #331). Middle: Game over Status. Right: Plots, Variables and Camera over Twin and
// TopicHealth (#328, #329, #332, #330); Plots is shown first.
// The dockspace has one central node: the slot that takes every change of the window's size, and the only one that
// stays as empty page when no panel is in it (ImGui gives the room of any other empty slot to its neighbour).
// DockBuilderSplitNode leaves that role with the part that is not split off, so the splits below cut the other slots
// off the Plots slot. A smaller window then makes the plots smaller, never the Game buttons; and until
// ReplayController exists, MazeView takes the whole left column.
constexpr float kLeftColumnRatio = 0.36F;     // of the whole width
constexpr float kMiddleColumnRatio = 0.492F;  // of what is right of the left column
constexpr float kMazeRowRatio = 0.74F;
constexpr float kGameRowRatio = 0.72F;
constexpr float kTwinRowRatio = 1.0F - 0.46F;

// The bus reports its connection only when asked, so the top bar asks on a timer (as the TypeScript app did).
constexpr std::chrono::milliseconds kBusStatusCheckPeriod{250};
// How often late first replies are marked "no reply"; small next to COMMAND_REPLY_TIMEOUT_MS.
constexpr std::chrono::milliseconds kReplyCheckPeriod{50};

void build_default_layout(ImGuiID dockspace_id, ImVec2 size) {
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace_id, size);
  ImGuiID left_column = 0;
  ImGuiID other_columns = 0;
  ImGui::DockBuilderSplitNode(dockspace_id, ImGuiDir_Left, kLeftColumnRatio, &left_column, &other_columns);
  ImGuiID middle_column = 0;
  ImGuiID right_column = 0;
  ImGui::DockBuilderSplitNode(other_columns, ImGuiDir_Left, kMiddleColumnRatio, &middle_column, &right_column);
  ImGuiID maze_slot = 0;
  ImGuiID replay_slot = 0;
  ImGui::DockBuilderSplitNode(left_column, ImGuiDir_Up, kMazeRowRatio, &maze_slot, &replay_slot);
  ImGuiID game_slot = 0;
  ImGuiID status_slot = 0;
  ImGui::DockBuilderSplitNode(middle_column, ImGuiDir_Up, kGameRowRatio, &game_slot, &status_slot);
  ImGuiID twin_slot = 0;
  ImGuiID plots_slot = 0;
  ImGui::DockBuilderSplitNode(right_column, ImGuiDir_Down, kTwinRowRatio, &twin_slot, &plots_slot);
  ImGui::DockBuilderDockWindow(kGamePanelTitle, game_slot);
  ImGui::DockBuilderDockWindow(kStatusPanelTitle, status_slot);
  ImGui::DockBuilderDockWindow(kMazeViewTitle, maze_slot);
  ImGui::DockBuilderDockWindow(kPlotsPanelTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kVariablesPanelTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kCameraPanelTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kTopicHealthTitle, twin_slot);
  ImGui::DockBuilderFinish(dockspace_id);
}

// The dark frame of a panel, around its content below the tabs (ImGui draws no border around a docked window).
void draw_panel_frame() {
  ImGuiWindow* window = ImGui::GetCurrentWindow();
  const ImVec2 min{window->Pos.x, window->InnerRect.Min.y};
  const ImVec2 max{window->Pos.x + window->Size.x, window->Pos.y + window->Size.y};
  ImGui::PushClipRect(min, max, false);
  draw_frame(window->DrawList, min, max, ImGui::GetColorU32(theme::kInk), theme::kLine);
  ImGui::PopClipRect();
}

// ImGui fills the gaps between docked panels with the border colour, which is ink: they are painted over in the page
// colour, as in the prototype. Drawn after DockSpace(), so on top of ImGui's fill.
void paint_gaps(const ImGuiDockNode* node) {
  if (node == nullptr || !node->IsSplitNode()) {
    return;
  }
  const ImGuiDockNode* first = node->ChildNodes[0];
  const ImGuiDockNode* second = node->ChildNodes[1];
  if (first->IsVisible && second->IsVisible && node->HostWindow != nullptr) {
    ImVec2 low = first->Pos;
    ImVec2 high{second->Pos.x + second->Size.x, second->Pos.y + second->Size.y};
    if (node->SplitAxis == ImGuiAxis_X) {
      low.x = first->Pos.x + first->Size.x;
      high.x = second->Pos.x;
    } else {
      low.y = first->Pos.y + first->Size.y;
      high.y = second->Pos.y;
    }
    node->HostWindow->DrawList->AddRectFilled(low, high, ImGui::GetColorU32(theme::kPaper));
  }
  paint_gaps(first);
  paint_gaps(second);
}

std::vector<std::string> no_controls() { return {}; }

// The default until VariablesPanel (#329) gives the value of the cs key.
std::chrono::milliseconds health_check_period() {
  const int rate_hz = default_variables(kAppVariablesKey).at(kHealthCheckRateVariable).get<int>();
  return std::chrono::milliseconds(std::chrono::seconds(1)) / rate_hz;
}

}  // namespace

App::App(EventLoop& loop, Bus& bus)
    : loop_(loop),
      bus_(bus),
      ui_log_(TestLog::from_environment(kUiLogEnvironment)),
      sender_(bus),
      top_bar_(loop, bus, sender_, ui_log_),
      status_panel_(bus),
      game_panel_(bus, sender_, ui_log_),
      maze_view_(bus, sender_, ui_log_),
      plots_panel_(bus, DrawLog(TestLog::from_environment(kDrawLogEnvironment))),
      camera_panel_(bus),
      variables_panel_(bus, sender_, ui_log_),
      topic_health_(bus, TestLog::from_environment(kHealthLogEnvironment),
                    [this](std::string_view topic, bool is_missing) { show_missing_data(topic, is_missing); }) {
  ClosablePanel game;
  game.title = kGamePanelTitle;
  game.draw = [this] {
    if (!top_bar_.is_progress_in_top_bar()) {
      top_bar_.draw_progress_in_panel();  // a narrow window has no room for it in the top bar (#327)
    }
    game_panel_.draw();
  };
  game.controls = [this] { return game_panel_.controls(); };
  panels_.push_back(std::move(game));

  ClosablePanel status;
  status.title = kStatusPanelTitle;
  status.draw = [this] { status_panel_.draw(); };
  status.controls = no_controls;
  panels_.push_back(std::move(status));

  ClosablePanel maze;
  maze.title = kMazeViewTitle;
  maze.draw = [this] { maze_view_.draw(); };
  maze.controls = no_controls;
  panels_.push_back(std::move(maze));

  ClosablePanel plots;
  plots.title = kPlotsPanelTitle;
  plots.draw = [this] { plots_panel_.draw(); };
  plots.controls = no_controls;
  panels_.push_back(std::move(plots));

  ClosablePanel variables;
  variables.title = kVariablesPanelTitle;
  variables.draw = [this] { variables_panel_.draw(); };
  variables.controls = [this] { return variables_panel_.controls(); };
  panels_.push_back(std::move(variables));

  // PORTING.md section 9: closed by default, subscribed to vision/image only while open.
  ClosablePanel camera;
  camera.title = kCameraPanelTitle;
  camera.is_open_by_default = false;
  camera.draw = [this] { camera_panel_.draw(); };
  camera.controls = no_controls;
  camera.on_open = [this] { camera_panel_.on_open(); };
  camera.on_close = [this] { camera_panel_.on_close(); };
  panels_.push_back(std::move(camera));

  ClosablePanel topic_health;
  topic_health.title = kTopicHealthTitle;
  topic_health.draw = [this] { topic_health_.draw(); };
  topic_health.controls = no_controls;
  panels_.push_back(std::move(topic_health));

  open_default_panels(panels_);
}

App::~App() {
  for (const EventLoop::TimerId timer : timers_) {
    loop_.cancel(timer);
  }
}

void App::start() {
  ui_log_.log_layout(top_bar_.controls(), shown_panels());  // test E-T16, before any bus message
  show_bus_status();
  timers_.push_back(loop_.call_every(kBusStatusCheckPeriod, [this] { show_bus_status(); }));
  timers_.push_back(loop_.call_every(kReplyCheckPeriod, [this] { sender_.check_timeouts(); }));
  // Also while its panel is closed: the warnings outside the panel come from these checks.
  timers_.push_back(loop_.call_every(health_check_period(), [this] { topic_health_.check_topics(now_s()); }));
  // The panels subscribed before this; the bus subscribes every pattern once it connects and the broker then sends
  // the retained messages.
  bus_.connect();
}

void App::draw_frame() {
  draw_menu_bar();
  draw_top_bar();
  draw_dockspace();
  variables_panel_.update();  // also while its panel is closed: the E-T5 lines follow the replies
  draw_panels();
  top_bar_.draw_e_stop();  // after the panels and the menus
  report_open_changes(panels_);
  // EndFrame brings the window that was clicked to the front. The E-stop goes in front of it after that, so it is the
  // front window in this frame's picture and for the next frame's mouse: no panel, menu or list can cover it (E-R2).
  ImGui::EndFrame();
  ImGui::BringWindowToDisplayFront(ImGui::FindWindowByName(kEStopWindow));
}

void App::show_bus_status() {
  const bool is_connected = bus_.is_connected();
  top_bar_.set_banner(Banner::kBusNotConnected, !is_connected);
  if (!is_connected) {
    game_panel_.update_buttons(std::nullopt);
  }
}

void App::show_missing_data(std::string_view topic, bool is_missing) {
  if (topic == topics::kGameState) {
    top_bar_.set_banner(Banner::kNoGameManager, is_missing);
    // Only the game buttons: the E-stop is in the top bar and stays enabled.
    if (is_missing) {
      game_panel_.update_buttons(std::nullopt);
    }
    return;
  }
  if (topic == topics::kPlatformState) {
    top_bar_.set_banner(Banner::kPlatformNotConnected, is_missing);
    return;
  }
  // StatusPanel ignores topics it does not show, and ends the missing state itself on the next message.
  if (is_missing) {
    status_panel_.set_missing(topic);
  }
}

void App::draw_menu_bar() {
  // No lines around the menu bar or under it; its height is the text and the frame padding (36 pixels).
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0F);
  const bool is_visible = ImGui::BeginMainMenuBar();
  ImGui::PopStyleVar(kMenuBarStyleVars);  // the menu itself has its border
  if (!is_visible) {
    return;
  }
  if (ImGui::BeginMenu(kViewMenu)) {
    for (ClosablePanel& panel : panels_) {
      ImGui::MenuItem(panel.title.c_str(), nullptr, &panel.is_open);
    }
    ImGui::Separator();
    if (ImGui::MenuItem(kResetLayoutItem)) {
      open_default_panels(panels_);
      is_layout_reset_pending_ = true;
    }
    ImGui::EndMenu();
  }
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0F);  // EndMainMenuBar draws the line under the bar with it
  ImGui::EndMainMenuBar();
  ImGui::PopStyleVar();
}

void App::draw_top_bar() {
  // The cards sit on the page from edge margin to edge margin, right under the menu bar.
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::kGap, 0.0F));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  const bool is_visible =
      ImGui::BeginViewportSideBar(kTopBarWindow, ImGui::GetMainViewport(), ImGuiDir_Up, kTopBarHeight, kTopBarFlags);
  ImGui::PopStyleVar(kPageStyleVars);  // the warnings pop-up opened from the strip keeps the usual padding
  if (is_visible) {
    top_bar_.draw();
  }
  ImGui::End();  // BeginViewportSideBar needs End() whatever it returned
}

void App::draw_dockspace() {
  // The menu bar and the top bar have taken their part of the viewport; the page with the panels gets the rest, with
  // the same margin all round as between the panels.
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  ImGui::SetNextWindowPos(viewport->WorkPos);
  ImGui::SetNextWindowSize(viewport->WorkSize);
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::kGap, theme::kGap));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  ImGui::Begin(kDockHostWindow, nullptr, kDockHostFlags);
  ImGui::PopStyleVar(kPageStyleVars);
  const ImGuiID dockspace_id = ImHashStr(kDockspaceName);
  if (is_layout_reset_pending_) {
    build_default_layout(dockspace_id, ImGui::GetContentRegionAvail());
    is_layout_reset_pending_ = false;
  }
  ImGui::DockSpace(dockspace_id);
  paint_gaps(ImGui::DockBuilderGetNode(dockspace_id));
  ImGui::End();  // Begin needs End() whatever it returned
}

void App::draw_panels() {
  // The design's panels have their close button on the tab and no docking menu (#327).
  ImGuiWindowClass panel_class;
  panel_class.DockNodeFlagsOverrideSet = ImGuiDockNodeFlags_NoWindowMenuButton | ImGuiDockNodeFlags_NoCloseButton;
  for (ClosablePanel& panel : panels_) {
    if (!panel.is_open) {
      continue;
    }
    ImGui::SetNextWindowClass(&panel_class);
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kWhite);  // a panel is white on the page
    const bool is_visible = ImGui::Begin(panel.title.c_str(), &panel.is_open, kPanelFlags);
    ImGui::PopStyleColor();
    if (is_visible) {
      draw_panel_frame();
      // The content scrolls in a region inside the frame: ImGui lets a window's content reach its bottom edge, where
      // it would cover the frame.
      if (ImGui::BeginChild(kPanelContentId, ImVec2(0.0F, 0.0F), ImGuiChildFlags_None, ImGuiWindowFlags_NoBackground)) {
        panel.draw();
      }
      ImGui::EndChild();  // BeginChild needs EndChild() whatever it returned
    }
    ImGui::End();  // Begin needs End() whatever it returned
  }
}

std::vector<ShownPanel> App::shown_panels() const {
  std::vector<ShownPanel> shown;
  for (const ClosablePanel& panel : panels_) {
    shown.push_back(ShownPanel{panel.title, panel.controls()});
  }
  return shown;
}

}  // namespace ondos::control_station
