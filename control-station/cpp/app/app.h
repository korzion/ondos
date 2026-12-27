// The Control Station page (E.5, PORTING.md section 9): one window with a menu bar, the top bar under it and a
// dockspace with the panels. Every panel is an ImGui window that can be closed and opened again from the View menu;
// the default layout is built at every start (no layout file) and again by View > Reset layout.
//
// The look is the redesign of #327 (app/theme.h): dark panels framed in grey lines on a darker page, a thin top bar,
// and a default layout with Game and Status in a fixed column on the left and the Log across the bottom. The panel of
// a later issue (ReplayController #331) adds one ClosablePanel entry and docks it in its slot of that layout.
#pragma once

#include <memory>
#include <string_view>
#include <vector>

#include "app/camera_panel.h"
#include "app/closable_panel.h"
#include "app/close_question.h"
#include "app/command_sender.h"
#include "app/game_panel.h"
#include "app/maze_view.h"
#include "app/plots_panel.h"
#include "app/status_panel.h"
#include "app/top_bar.h"
#include "app/topic_health_monitor.h"
#include "app/twin_panel.h"
#include "app/ui_log.h"
#include "app/variables_panel.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"

namespace ondos::control_station {

// The app's program id (IF-03): the envelope writer and sys/online/cs_app, which the launcher waits for.
inline constexpr std::string_view kCsAppProgram = "cs_app";

class App {
 public:
  // Creates the panels and their subscriptions; nothing is drawn or connected yet. camera_texture shows the camera
  // image; without one (the tests) the Camera panel keeps only the image's place.
  App(EventLoop& loop, Bus& bus, std::unique_ptr<CameraTexture> camera_texture = nullptr);
  ~App();
  App(const App&) = delete;
  App& operator=(const App&) = delete;
  App(App&&) = delete;
  App& operator=(App&&) = delete;

  // E.5 "On start": logs the layout (E-T16), shows the bus status, starts the timers and connects the bus.
  void start();

  // One frame of the page, after ImGui::NewFrame(). It ends the frame itself (ImGui::EndFrame()) to put the E-stop
  // in front; ImGui::Render() comes next.
  void draw_frame();

  // The window's close button was pressed: during a game the operator is asked first.
  void request_close();
  [[nodiscard]] bool is_close_confirmed() const;
  [[nodiscard]] bool is_close_question_open() const;

  // The window was shown, or moved to a screen with this refresh rate (0 when unknown): the E-T14 screen line of the
  // Twin's frame log.
  void log_display(double display_hz);

 private:
  void show_bus_status();
  // What a missing topic turns on outside the health panel (E.8, IF-07 "What the app reads").
  void show_missing_data(std::string_view topic, bool is_missing);
  void draw_menu_bar();
  void draw_top_bar();
  void draw_dockspace();
  void fit_game_slot(float page_height);
  void draw_panels();
  [[nodiscard]] std::vector<ShownPanel> shown_panels() const;

  EventLoop& loop_;
  Bus& bus_;
  UiLog ui_log_;
  CommandSender sender_;
  TopBar top_bar_;
  StatusPanel status_panel_;
  GamePanel game_panel_;
  MazeView maze_view_;
  PlotsPanel plots_panel_;
  CameraPanel camera_panel_;
  VariablesPanel variables_panel_;
  TwinPanel twin_panel_;
  TopicHealthMonitor topic_health_;
  CloseQuestion close_question_;
  std::vector<ClosablePanel> panels_;
  bool is_layout_reset_pending_ = true;  // at every start, after View > Reset layout and at a new display scale
  float layout_scale_ = 0.0F;            // the display scale the layout was built at
  unsigned int game_slot_ = 0;           // the dock nodes of Game and Status in the default layout
  unsigned int status_slot_ = 0;
  float fitted_page_height_ = 0.0F;      // what the Game slot was last fitted to
  float fitted_game_height_ = 0.0F;
  std::vector<EventLoop::TimerId> timers_;
};

}  // namespace ondos::control_station
