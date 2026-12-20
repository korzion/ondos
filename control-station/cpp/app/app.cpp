#include "app/app.h"

#include <imgui.h>
#include <imgui_internal.h>  // DockBuilder, BeginViewportSideBar and BringWindowToDisplayFront

#include <chrono>
#include <optional>
#include <utility>

#include "app/draw_log.h"
#include "app/test_log.h"

namespace ondos::control_station {
namespace {

constexpr char kGamePanelTitle[] = "Game";
constexpr char kStatusPanelTitle[] = "Status";
constexpr char kMazeViewTitle[] = "Maze";
constexpr char kPlotsPanelTitle[] = "Plots";
constexpr char kCameraPanelTitle[] = "Camera";
constexpr char kTwinPanelTitle[] = "Twin";

constexpr char kViewMenu[] = "View";
constexpr char kResetLayoutItem[] = "Reset layout";
constexpr char kTopBarWindow[] = "##top_bar";
constexpr char kDockspaceName[] = "ondos_dockspace";

// The top bar has two rows: the E-stop with the game state, and the banners.
constexpr float kTopBarRows = 2.0F;
constexpr ImGuiWindowFlags kTopBarFlags =
    ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse | ImGuiWindowFlags_NoSavedSettings;

// Default layout: GamePanel on the left; Status above Maze on the right. Plots and the Twin are tabs next to Maze,
// and Camera opens there too (it is closed by default).
constexpr float kGameColumnRatio = 0.4F;
constexpr float kStatusRowRatio = 0.3F;

// The bus reports its connection only when asked, so the top bar asks on a timer (as the TypeScript app did).
constexpr std::chrono::milliseconds kBusStatusCheckPeriod{250};
// How often late first replies are marked "no reply"; small next to COMMAND_REPLY_TIMEOUT_MS.
constexpr std::chrono::milliseconds kReplyCheckPeriod{50};

void build_default_layout(ImGuiID dockspace_id, ImVec2 size) {
  ImGui::DockBuilderRemoveNode(dockspace_id);
  ImGui::DockBuilderAddNode(dockspace_id, ImGuiDockNodeFlags_DockSpace);
  ImGui::DockBuilderSetNodeSize(dockspace_id, size);
  ImGuiID game_node = 0;
  ImGuiID right_node = 0;
  ImGui::DockBuilderSplitNode(dockspace_id, ImGuiDir_Left, kGameColumnRatio, &game_node, &right_node);
  ImGuiID status_node = 0;
  ImGuiID maze_node = 0;
  ImGui::DockBuilderSplitNode(right_node, ImGuiDir_Up, kStatusRowRatio, &status_node, &maze_node);
  ImGui::DockBuilderDockWindow(kGamePanelTitle, game_node);
  ImGui::DockBuilderDockWindow(kStatusPanelTitle, status_node);
  ImGui::DockBuilderDockWindow(kMazeViewTitle, maze_node);
  ImGui::DockBuilderDockWindow(kPlotsPanelTitle, maze_node);
  ImGui::DockBuilderDockWindow(kTwinPanelTitle, maze_node);
  ImGui::DockBuilderDockWindow(kCameraPanelTitle, maze_node);
  ImGui::DockBuilderFinish(dockspace_id);
}

std::vector<std::string> no_controls() { return {}; }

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
      twin_panel_(bus, TestLog::from_environment(kTwinLogEnvironment)) {
  ClosablePanel game;
  game.title = kGamePanelTitle;
  game.draw = [this] { game_panel_.draw(); };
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
  // The panels subscribed before this; the bus subscribes every pattern once it connects and the broker then sends
  // the retained messages.
  bus_.connect();
}

void App::draw_frame() {
  draw_menu_bar();
  draw_top_bar();
  draw_dockspace();
  draw_panels();
  top_bar_.draw_e_stop();  // after the panels and the menus
  report_open_changes(panels_);
  // EndFrame brings the window that was clicked to the front. The E-stop goes in front of it after that, so it is the
  // front window in this frame's picture and for the next frame's mouse: no panel, menu or list can cover it (E-R2).
  ImGui::EndFrame();
  ImGui::BringWindowToDisplayFront(ImGui::FindWindowByName(kEStopWindow));
}

void App::log_display(double display_hz) { twin_panel_.log_display(display_hz); }

void App::show_bus_status() {
  const bool is_connected = bus_.is_connected();
  top_bar_.set_banner(Banner::kBusNotConnected, !is_connected);
  if (!is_connected) {
    game_panel_.update_buttons(std::nullopt);
  }
}

void App::draw_menu_bar() {
  if (!ImGui::BeginMainMenuBar()) {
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
  ImGui::EndMainMenuBar();
}

void App::draw_top_bar() {
  const float padding = ImGui::GetStyle().WindowPadding.y;
  const float height = ImGui::GetFrameHeightWithSpacing() * kTopBarRows + padding + padding;  // above and below
  if (ImGui::BeginViewportSideBar(kTopBarWindow, ImGui::GetMainViewport(), ImGuiDir_Up, height, kTopBarFlags)) {
    top_bar_.draw();
  }
  ImGui::End();  // BeginViewportSideBar needs End() whatever it returned
}

void App::draw_dockspace() {
  const ImGuiViewport* viewport = ImGui::GetMainViewport();
  const ImGuiID dockspace_id = ImHashStr(kDockspaceName);
  if (is_layout_reset_pending_) {
    // The menu bar and the top bar have taken their part of the viewport; the dockspace gets the rest.
    build_default_layout(dockspace_id, viewport->WorkSize);
    is_layout_reset_pending_ = false;
  }
  ImGui::DockSpaceOverViewport(dockspace_id, viewport);
}

void App::draw_panels() {
  for (ClosablePanel& panel : panels_) {
    if (!panel.is_open) {
      continue;
    }
    if (ImGui::Begin(panel.title.c_str(), &panel.is_open)) {
      panel.draw();
    } else if (panel.on_hidden) {
      panel.on_hidden();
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
