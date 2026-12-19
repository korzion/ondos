// TopBar (E.5): state, mode, time and banners at the top of the page, and the E-stop. It is a fixed strip under the
// menu bar, never a panel: it cannot be closed or moved, so the E-stop is always on screen. The TypeScript TopBar
// (control-station/src/renderer/topBar.ts) is the specification.
//
// The E-stop button is a small window of its own, drawn in the place the strip keeps for it and in front of every
// other window, menus and lists included, so nothing can cover it (E-R2). Until the final design places the E-stop,
// this keeps it clickable wherever it ends up (#327).
#pragma once

#include <array>
#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include <imgui.h>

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
  // of the frame.
  void draw();
  void draw_e_stop();

  // The controls of the strip, for the UI log's layout line (E-T16).
  [[nodiscard]] std::vector<std::string> controls() const;

  [[nodiscard]] bool is_banner_on(Banner kind) const;
  // E-R2: enabled whenever the bus is connected, in every game state.
  [[nodiscard]] bool is_e_stop_enabled() const;
  [[nodiscard]] const std::string& state_text() const;

 private:
  void on_edit_state(const msg::VisionEditState& msg);
  void on_platform_state(const msg::PlatformState& msg);
  void cancel_e_stop_timer();
  [[nodiscard]] std::string banner_text(Banner kind) const;
  void draw_state_row();
  void draw_banner_row();
  [[nodiscard]] bool draw_e_stop_button() const;

  EventLoop& loop_;
  Bus& bus_;
  CommandSender& sender_;
  UiLog& ui_log_;
  std::vector<SubscriptionId> subscriptions_;
  std::array<bool, kBannerCount> banners_{};
  bool is_e_stop_enabled_ = false;  // until the app reports the bus status
  std::string state_text_;
  std::optional<msg::State> current_state_;
  std::string maze_change_reason_;
  std::optional<EventLoop::TimerId> e_stop_timer_;
  std::optional<std::string> e_stop_request_id_;
  ImVec2 e_stop_place_{};  // top left of the E-stop's place in the strip, in screen coordinates
};

}  // namespace ondos::control_station
