#include "app/app.h"

#include <imgui.h>
#include <imgui_internal.h>  // DockBuilder, BeginViewportSideBar and BringWindowToDisplayFront

#include <algorithm>
#include <chrono>
#include <cmath>
#include <optional>
#include <utility>

#include "app/draw_log.h"
#include "app/test_log.h"
#include "app/theme.h"
#include "app/widgets.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "ondos/variable_rules.h"
#include "recorder/recorder.h"

namespace ondos::control_station {
namespace {

constexpr char kGamePanelTitle[] = "Game";
constexpr char kStatusPanelTitle[] = "Status";
constexpr char kMazeViewTitle[] = "Maze";
constexpr char kPlotsPanelTitle[] = "Plots";
constexpr char kCameraPanelTitle[] = "Camera";
constexpr char kTwinPanelTitle[] = "Twin";
constexpr char kVariablesPanelTitle[] = "Variables";
constexpr char kLogPanelTitle[] = "Log";
constexpr char kTopicHealthTitle[] = "TopicHealth";
constexpr char kReplayTitle[] = "Replay";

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

// Default layout of the redesign of #327. Left, a column of fixed width: Game over Status. Right of it: MazeView and
// Twin as tabs (#328, #332), beside Plots, Variables and Camera (#328, #329, #332), and the Log under both, across the
// page. TopicHealth (#330) is a tab beside Plots. Replay (#331) is a tab beside the Log, so that every other panel
// stays in view and shows the replayed game.
// The dockspace has one central node: the slot that takes every change of the window's size, and the only one that
// stays as empty page when no panel is in it (ImGui gives the room of any other empty slot to its neighbour).
// DockBuilderSplitNode leaves that role with the part that is not split off, so the splits below cut the other slots
// off the Plots slot. A smaller window then makes the plots smaller, never the Game buttons.
constexpr float kLeftColumnWidth = 380.0F;    // two buttons side by side
constexpr float kMaxLeftColumnRatio = 0.4F;   // of the whole width, on a narrow window
constexpr float kGameRowRatio = 0.66F;        // of the left column, until fit_game_slot()
constexpr float kMinStatusHeight = 95.0F;     // the least fit_game_slot() leaves for Status: its tab and a line
constexpr float kLogRowRatio = 0.24F;         // of what is right of the left column
constexpr float kMazeColumnRatio = 0.5F;      // of what is above the log

// The bus reports its connection only when asked, so the top bar asks on a timer (as the TypeScript app did).
constexpr std::chrono::milliseconds kBusStatusCheckPeriod{250};
// How often late first replies are marked "no reply"; small next to COMMAND_REPLY_TIMEOUT_MS.
constexpr std::chrono::milliseconds kReplyCheckPeriod{50};

struct LeftColumn {
  ImGuiID game_slot = 0;
  ImGuiID status_slot = 0;
};

LeftColumn build_default_layout(ImGuiID dockspace_id, ImVec2 size) {
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace_id, size);
  const float left_ratio =
      size.x > 0.0F ? std::min(kMaxLeftColumnRatio, theme::scaled(kLeftColumnWidth) / size.x) : kMaxLeftColumnRatio;
  ImGuiID left_column = 0;
  ImGuiID other_columns = 0;
  ImGui::DockBuilderSplitNode(dockspace_id, ImGuiDir_Left, left_ratio, &left_column, &other_columns);
  LeftColumn slots;
  ImGui::DockBuilderSplitNode(left_column, ImGuiDir_Up, kGameRowRatio, &slots.game_slot, &slots.status_slot);
  ImGuiID log_slot = 0;
  ImGuiID upper_row = 0;
  ImGui::DockBuilderSplitNode(other_columns, ImGuiDir_Down, kLogRowRatio, &log_slot, &upper_row);
  ImGuiID maze_slot = 0;
  ImGuiID plots_slot = 0;
  ImGui::DockBuilderSplitNode(upper_row, ImGuiDir_Left, kMazeColumnRatio, &maze_slot, &plots_slot);
  ImGui::DockBuilderDockWindow(kGamePanelTitle, slots.game_slot);
  ImGui::DockBuilderDockWindow(kStatusPanelTitle, slots.status_slot);
  ImGui::DockBuilderDockWindow(kMazeViewTitle, maze_slot);
  ImGui::DockBuilderDockWindow(kTwinPanelTitle, maze_slot);
  ImGui::DockBuilderDockWindow(kPlotsPanelTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kVariablesPanelTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kCameraPanelTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kTopicHealthTitle, plots_slot);
  ImGui::DockBuilderDockWindow(kLogPanelTitle, log_slot);
  ImGui::DockBuilderDockWindow(kReplayTitle, log_slot);
  ImGui::DockBuilderFinish(dockspace_id);
  return slots;
}

// The frame of a panel, around its content below the tabs (ImGui draws no border around a docked window).
void draw_panel_frame() {
  ImGuiWindow* window = ImGui::GetCurrentWindow();
  const ImVec2 min{window->Pos.x, window->InnerRect.Min.y};
  const ImVec2 max{window->Pos.x + window->Size.x, window->Pos.y + window->Size.y};
  ImGui::PushClipRect(min, max, false);
  draw_frame(window->DrawList, min, max, ImGui::GetColorU32(theme::kStroke), theme::scaled(theme::kLine));
  ImGui::PopClipRect();
}

// ImGui fills the gaps between docked panels with the border colour, kStroke: they are painted over in the page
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
    node->HostWindow->DrawList->AddRectFilled(low, high, ImGui::GetColorU32(theme::kPage));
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

App::App(EventLoop& loop, Bus& bus, std::unique_ptr<CameraTexture> camera_texture)
    : loop_(loop),
      bus_(bus),
      ui_log_(TestLog::from_environment(kUiLogEnvironment)),
      sender_(bus),
      top_bar_(loop, bus, sender_, ui_log_),
      status_panel_(bus),
      game_panel_(bus, sender_, ui_log_),
      maze_view_(bus, sender_, ui_log_),
      plots_panel_(bus, DrawLog(TestLog::from_environment(kDrawLogEnvironment))),
      camera_panel_(bus, TestLog::from_environment(kCameraLogEnvironment), std::move(camera_texture)),
      variables_panel_(bus, sender_, ui_log_),
      twin_panel_(bus, TestLog::from_environment(kTwinLogEnvironment)),
      topic_health_(bus, TestLog::from_environment(kHealthLogEnvironment),
                    [this](std::string_view topic, bool is_missing) { show_missing_data(topic, is_missing); }),
      replay_controller_(loop, bus, game_panel_, top_bar_, kDefaultRecordingFolder,
                         [this] { plots_panel_.clear(); }) {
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

  // The log is GamePanel's (E.5); the redesign of #327 shows it at the bottom of the page.
  ClosablePanel log;
  log.title = kLogPanelTitle;
  log.draw = [this] { game_panel_.draw_log(); };
  log.controls = no_controls;
  panels_.push_back(std::move(log));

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
  // E.10: the Twin receives messages only while it is open and draws only while it is shown.
  ClosablePanel twin;
  twin.title = kTwinPanelTitle;
  twin.draw = [this] { twin_panel_.draw(); };
  twin.controls = no_controls;
  twin.on_open = [this] { twin_panel_.on_open(); };
  twin.on_close = [this] { twin_panel_.on_close(); };
  twin.on_hidden = [this] { twin_panel_.on_hidden(); };
  panels_.push_back(std::move(twin));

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

  ClosablePanel replay;
  replay.title = kReplayTitle;
  replay.draw = [this] { replay_controller_.draw(); };
  replay.controls = [this] { return replay_controller_.controls(); };
  panels_.push_back(std::move(replay));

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
  close_question_.draw(game_panel_.last_known_state());
  top_bar_.draw_e_stop();  // after the panels and the menus
  report_open_changes(panels_);
  // EndFrame brings the window that was clicked to the front. The E-stop goes in front of it after that, so it is the
  // front window in this frame's picture and for the next frame's mouse: no panel, menu or list can cover it (E-R2).
  ImGui::EndFrame();
  ImGui::BringWindowToDisplayFront(ImGui::FindWindowByName(kEStopWindow));
}

void App::request_close() { close_question_.request_close(game_panel_.last_known_state()); }

bool App::is_close_confirmed() const { return close_question_.is_close_confirmed(); }

bool App::is_close_question_open() const { return close_question_.is_open(); }

void App::log_display(double display_hz) { twin_panel_.log_display(display_hz); }

void App::show_bus_status() {
  const bool is_connected = bus_.is_connected();
  top_bar_.set_banner(Banner::kBusNotConnected, !is_connected);
  if (!is_connected) {
    game_panel_.update_buttons(std::nullopt);
    replay_controller_.on_bus_lost();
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
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::scaled(theme::kGap), 0.0F));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  const bool is_visible = ImGui::BeginViewportSideBar(kTopBarWindow, ImGui::GetMainViewport(), ImGuiDir_Up,
                                                      theme::scaled(kTopBarHeight), kTopBarFlags);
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
  ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme::scaled(theme::kGap), theme::scaled(theme::kGap)));
  ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0F);
  ImGui::Begin(kDockHostWindow, nullptr, kDockHostFlags);
  ImGui::PopStyleVar(kPageStyleVars);
  const ImGuiID dockspace_id = ImHashStr(kDockspaceName);
  const ImVec2 page = ImGui::GetContentRegionAvail();
  // On a screen with another display scale the fixed left column needs another width, so the layout is built again.
  if (is_layout_reset_pending_ || layout_scale_ != theme::ui_scale()) {
    const LeftColumn slots = build_default_layout(dockspace_id, page);
    game_slot_ = slots.game_slot;
    status_slot_ = slots.status_slot;
    layout_scale_ = theme::ui_scale();
    fitted_page_height_ = 0.0F;
    is_layout_reset_pending_ = false;
  }
  fit_game_slot(page.y);
  ImGui::DockSpace(dockspace_id);
  paint_gaps(ImGui::DockBuilderGetNode(dockspace_id));
  ImGui::End();  // Begin needs End() whatever it returned
}

// Gives the Game slot the height of its buttons and Status the rest, so no button has to be scrolled to (review of
// #448). Only when the page or the content changes its height: a gap the operator dragged stays until then.
void App::fit_game_slot(float page_height) {
  ImGuiDockNode* game = ImGui::DockBuilderGetNode(game_slot_);
  const ImGuiDockNode* status = ImGui::DockBuilderGetNode(status_slot_);
  if (game == nullptr || status == nullptr || game->ParentNode == nullptr || game->ParentNode != status->ParentNode) {
    return;  // the operator moved a panel out of the column
  }
  const ImGuiStyle& style = ImGui::GetStyle();
  float height = ImGui::GetFrameHeight() + style.WindowPadding.y * 2.0F;  // the tabs and the panel's padding
  height += game_panel_.content_height(game->Size.x - style.WindowPadding.x * 2.0F);
  if (!top_bar_.is_progress_in_top_bar()) {
    height += TopBar::progress_in_panel_height();
  }
  if (page_height == fitted_page_height_ && height == fitted_game_height_) {
    return;
  }
  fitted_page_height_ = page_height;
  fitted_game_height_ = height;
  const float room = page_height - style.DockingSeparatorSize - theme::scaled(kMinStatusHeight);
  ImGui::DockBuilderSetNodeSize(game_slot_, {game->Size.x, std::max(1.0F, std::min(std::ceil(height), room))});
  game->WantLockSizeOnce = true;  // ImGui then gives Status what is left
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
    ImGui::PushStyleColor(ImGuiCol_WindowBg, theme::kPanel);  // a panel is lighter than the page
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
    } else if (panel.on_hidden) {
      panel.on_hidden();  // open but not shown (a tab behind another one): the Twin stops drawing (E.10)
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
