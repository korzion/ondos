// GamePanel (E.5, was StartTab): sends the game commands, greys out the buttons not allowed in the current state
// (IF-07, ondos/command_rules.h), keeps Resume greyed out until there is a valid route for the current maze_id
// (section 5.5), shows the reply to the last command and keeps the log. The replay controls are ReplayController's
// panel, which calls start_replay(). The TypeScript StartTab (control-station/src/renderer/startTab.ts) is the
// specification.
#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/command_sender.h"
#include "app/ui_log.h"
#include "ondos/bus.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// E.7 log_max_lines, until VariablesPanel (#329) gives the value of the cs key.
inline constexpr std::size_t kDefaultLogMaxLines = 200;

class GamePanel {
 public:
  // Subscribes to game/state, vision/maze and plan/route (replayed messages ignored: they never enable a live
  // button) and, for the log, to game/warning and vision/event (replayed ones marked [replay]).
  GamePanel(Bus& bus, CommandSender& sender, UiLog& ui_log);
  ~GamePanel();
  GamePanel(const GamePanel&) = delete;
  GamePanel& operator=(const GamePanel&) = delete;
  GamePanel(GamePanel&&) = delete;
  GamePanel& operator=(GamePanel&&) = delete;

  // ---- E.5 methods
  // Returns the request_id, or no value when the command could not be sent.
  std::optional<std::string> send_command(msg::CsCommand command);
  // Called by ReplayController. file is a name inside the replay tool's recordings folder.
  void start_replay(const std::string& file, double speed);
  // No state (no game/state yet, no GameManager, bus not connected) greys out every button.
  void update_buttons(std::optional<msg::State> state);
  // The state of the last game/state. Unlike the buttons it stays when the bus or GameManager is lost: the game may
  // still be running. Empty before the first game/state.
  [[nodiscard]] std::optional<msg::State> last_known_state() const { return last_known_state_; }
  void add_log(std::string_view topic, const Json& msg);

  // Not in the E.5 table (rule 9, noted on #327): every panel of the ImGui app draws itself once per frame. The log
  // is GamePanel's (E.5) but has a panel of its own in the redesign of #327, at the bottom of the page: the app's Log
  // panel calls draw_log().
  void draw();
  // The height draw() needs in a panel of this width, with the line of the last command.
  [[nodiscard]] float content_height(float width) const;
  void draw_log() const;

  // The controls in the order they appear, for the UI log's layout line (E-T16).
  [[nodiscard]] std::vector<std::string> controls() const;
  // The commands whose button is enabled, in the order the panel shows them (test E-T2).
  [[nodiscard]] const std::vector<msg::Command>& enabled_commands() const;
  // The reply to the last command as the panel shows it; empty before the first command.
  [[nodiscard]] std::string last_command_status() const;
  // Newest first.
  [[nodiscard]] const std::deque<std::string>& log_lines() const;

 private:
  [[nodiscard]] bool has_valid_route() const;
  [[nodiscard]] bool is_enabled(msg::Command cmd) const;
  void draw_mode_row();
  // The buttons in equal columns, as many as fit the panel's width (the prototype on #327).
  void draw_command_grid(const std::vector<msg::Command>& commands);
  // Draws the button width pixels wide; true when it was pressed (the click is logged).
  bool draw_command_button(msg::Command cmd, float width);

  Bus& bus_;
  CommandSender& sender_;
  UiLog& ui_log_;
  std::vector<SubscriptionId> subscriptions_;
  std::optional<msg::State> current_state_;
  std::optional<msg::State> last_known_state_;
  std::optional<std::string> maze_id_;
  std::optional<msg::PlanRoute> route_;
  std::vector<msg::Command> enabled_;
  msg::Mode selected_mode_ = msg::Mode::kGlove;
  std::optional<msg::Command> last_command_;
  std::optional<std::string> last_request_id_;  // empty when the last command could not be sent
  std::deque<std::string> log_lines_;
};

}  // namespace ondos::control_station
