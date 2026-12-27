// TopBar (E.5): state, mode, time and banners at the top of the page, and the E-stop. It is a fixed strip under the
// menu bar, never a panel: it cannot be closed or moved, so the E-stop is always on screen. The TypeScript TopBar
// (control-station/src/renderer/topBar.ts) is the specification.
//
// The look is the redesign of #327 (December 2026): one thin strip on the page. State, mode, time and progress, each
// a small label over its value; then the warnings (an amber tag while a banner is on; a click shows them all), and the
// E-stop (red) on the right, away from the View menu on the left. On a narrow window the progress moves to the top of
// the Game panel.
//
// The E-stop button is a small window of its own, drawn in the place the strip keeps for it and in front of every
// other window, menus and lists included, so nothing can cover it (E-R2).
#pragma once

#include <imgui.h>

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "app/command_sender.h"
#include "app/ui_log.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"

namespace ondos::control_station {

enum class Banner {
  kBusNotConnected,
  kNoGameManager,
  kPlatformNotConnected,
  kMazeChange,
  kBallNotVisible,
  kEStopNotConfirmed,
  kReplay,
};
inline constexpr std::size_t kBannerCount = 7;

// The ImGui window of the E-stop button; the app brings it to the front at the end of every frame.
inline constexpr char kEStopWindow[] = "##e_stop";

// The height of the strip, so the app can give it its room.
inline constexpr float kTopBarHeight = 64.0F;

// "MM:SS" of the game time.
std::string format_elapsed(double elapsed_s);

class TopBar {
 public:
  TopBar(EventLoop& loop, Bus& bus, CommandSender& sender, UiLog& ui_log);
  ~TopBar();
  TopBar(const TopBar&) = delete;
  TopBar& operator=(const TopBar&) = delete;
  TopBar(TopBar&&) = delete;
  TopBar& operator=(TopBar&&) = delete;

  // ---- E.5 methods
  void on_game_state(const msg::GameState& msg);
  void on_ball(const msg::VisionBall& msg);
  void set_banner(Banner kind, bool is_on);
  void send_e_stop();

  // Not in the E.5 table (rule 9, noted on #327): every panel of the ImGui app draws itself once per frame. draw()
  // draws the strip and keeps the place of the E-stop; draw_e_stop() draws the button there, after every other window
  // of the frame. Below a window width of 1600 px the progress leaves the strip (is_progress_in_top_bar() false) and
  // draw_progress_in_panel() draws it as one row at the top of the Game panel, as in Arif's prototype.
  void draw();
  void draw_e_stop();
  void draw_progress_in_panel() const;
  // The height draw_progress_in_panel() takes, with the space under it.
  [[nodiscard]] static float progress_in_panel_height();
  [[nodiscard]] bool is_progress_in_top_bar() const;

  // The controls of the strip, for the UI log's layout line (E-T16).
  [[nodiscard]] std::vector<std::string> controls() const;

  [[nodiscard]] bool is_banner_on(Banner kind) const;
  // E-R2: enabled whenever the bus is connected, in every game state.
  [[nodiscard]] bool is_e_stop_enabled() const;
  [[nodiscard]] const std::string& state_text() const;
  // The progress's words: "11 cells to the exit", "No maze" or "Distance unknown". Empty before game/state.
  [[nodiscard]] std::string progress_text() const;
  // The banners that are on, the most urgent first (the E-stop warning before all others), as the warning tag and
  // its details show them.
  [[nodiscard]] std::vector<std::string> warning_texts() const;

 private:
  void on_edit_state(const msg::VisionEditState& msg);
  void on_platform_state(const msg::PlatformState& msg);
  void cancel_e_stop_timer();
  [[nodiscard]] std::string banner_text(Banner kind) const;
  [[nodiscard]] std::string e_stop_reply_text() const;
  // Each draws one part of the strip from left to top and returns its right edge.
  [[nodiscard]] float draw_state_parts(float left, float top) const;
  [[nodiscard]] float draw_progress_part(float left, float top) const;
  void draw_warnings(ImVec2 min, ImVec2 max) const;
  void draw_warning_details(ImVec2 top_left) const;
  [[nodiscard]] bool draw_e_stop_button() const;

  EventLoop& loop_;
  Bus& bus_;
  CommandSender& sender_;
  UiLog& ui_log_;
  std::vector<SubscriptionId> subscriptions_;
  std::array<bool, kBannerCount> banners_{};
  bool is_e_stop_enabled_ = false;  // until the app reports the bus status
  std::string state_text_;
  std::optional<msg::GameState> game_state_;
  std::string maze_change_reason_;
  std::optional<EventLoop::TimerId> e_stop_timer_;
  std::optional<std::string> e_stop_request_id_;
  bool is_progress_in_top_bar_ = true;
  ImVec2 e_stop_place_{};  // top left of the E-stop button, in screen coordinates
  ImVec2 e_stop_size_{};
};

}  // namespace ondos::control_station
