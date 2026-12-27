// GameManager (E.5): decides state, mode, progress, finish and warnings and publishes game/state and game/warning.
// The rules are those of section 5 and IF-05 of the Module Design Document; the TypeScript GameManager
// (control-station/game-manager/game_manager.ts) is the specification of this port.
//
// Time: every handler reads the injected clock once; tick(now_s) gets the time from its caller. Message ages are
// judged from the envelope timestamp_s (IF-03), so tests can run on a fake clock.
//
// Inputs come from the Bus (main.cpp), which already drops replayed messages (writer = replay), repeated deliveries
// and retained cs/variables, and has checked every message (IF-07). Everything runs in the loop thread.
#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

#include "game_manager/game_limits.h"
#include "game_manager/game_variables.h"
#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/freshness.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::control_station {

// The program id of IF-03; it is the writer of everything GameManager publishes.
inline constexpr std::string_view kGameManagerProgram = "game_manager";

class GameManager {
 public:
  // Publishes the topic's own fields; main.cpp passes Bus::publish, tests record the messages.
  using Publish = std::function<void(std::string_view topic, Json fields)>;
  // The laptop clock of IF-03 (now_s in main.cpp).
  using Clock = std::function<double()>;

  // previous_state is the retained game/state of a previous run, if one was found (section 5.4). variables are the
  // values to start with: main.cpp passes those of the variables file (IF-07, C++ versions).
  GameManager(Publish publish, Clock clock, std::optional<msg::GameState> previous_state = std::nullopt,
              GameVariables variables = default_game_variables());

  // ---- E.5 methods
  void on_command(const Delivered<msg::CsCommand>& command);
  void on_ball(const Delivered<msg::VisionBall>& ball);
  void on_maze(const Delivered<msg::VisionMaze>& maze);
  void on_route(const Delivered<msg::PlanRoute>& route);
  void on_edit_state(const Delivered<msg::VisionEditState>& edit_state);
  void on_platform_state(const Delivered<msg::PlatformState>& platform);
  void on_glove_state(const Delivered<msg::GloveState>& glove);
  // Called at 10 Hz: time-based rules, then the heartbeat.
  void tick(double now_s);

  // ---- Not in the E.5 method list, read for the reasons given in game_manager.cpp
  void on_distance_map(const Delivered<msg::PlanDistanceMap>& distance_map);
  void on_online(std::string_view program, bool is_online);
  // True when a value changed, so the caller saves them; false when all stay the same or the message was rejected.
  bool on_variables(const Json& message);
  [[nodiscard]] const GameVariables& variables() const { return variables_; }

 private:
  // The newest message of one input, its envelope timestamp_s and the freshness of the input.
  template <typename Message>
  struct Input {
    explicit Input(double max_age_ms) : freshness(max_age_ms) {}
    void receive(const Delivered<Message>& delivered) {
      message = delivered.message;
      timestamp_s = delivered.envelope.timestamp_s;
      freshness.mark(timestamp_s);
    }
    std::optional<Message> message;
    double timestamp_s = 0.0;
    Freshness freshness;
  };

  // Empty when the command is accepted, otherwise the reason it is rejected.
  using Rejection = std::optional<std::string>;

  struct StillWindow {
    BoardPoint centre;
    double since_s = 0.0;
  };

  // A clear_e_stop that waits for the platform (IF-07): its command time, when it fails and whom to answer.
  struct PendingClearEStop {
    double command_time_s = 0.0;
    double deadline_s = 0.0;
    std::optional<std::string> request_id;
  };

  // commands
  Rejection run_command(const msg::CsCommand& command, double command_time_s, double now_s);
  Rejection handle_start(double now_s);
  Rejection handle_pause(double now_s);
  Rejection handle_resume(double now_s);
  Rejection handle_stop(double now_s);
  Rejection handle_new_game(double now_s);
  Rejection handle_set_mode(std::optional<msg::Mode> mode, double now_s);
  Rejection handle_e_stop(double now_s);
  Rejection handle_clear_e_stop(const std::optional<std::string>& request_id, double command_time_s, double now_s);
  void handle_read_maze(double command_time_s, double now_s);
  void reply_to_command(const msg::CsCommand& command, const Rejection& rejection);
  void send_reply(const std::optional<std::string>& request_id, std::optional<msg::Command> cmd,
                  msg::ReplyResult result, const std::optional<std::string>& reason);

  // transitions
  void enter_ready(double now_s);
  void start_game(double now_s);
  void continue_game(double now_s);
  void pause(double now_s, const std::string& reason);
  void finish(double now_s, msg::Result result);
  void enter_e_stop(double now_s);
  void try_clear_e_stop(double now_s);
  void expire_clear_e_stop(double now_s);
  void end_clear_e_stop(msg::ReplyResult result, const std::optional<std::string>& reason);
  void change_maze(const std::string& maze_id, double now_s);
  void change_mode(msg::Mode mode, double now_s);
  void set_state(msg::State next, double now_s);
  [[nodiscard]] std::string not_allowed() const;

  // rules run on every message and tick
  void update(double now_s);
  void try_enter_ready(double now_s);
  void check_playing(double now_s);
  [[nodiscard]] std::optional<std::string> pause_reason(double now_s) const;
  [[nodiscard]] std::string resume_blockers(double now_s) const;
  [[nodiscard]] std::string start_blockers(double now_s) const;

  // conditions
  [[nodiscard]] bool is_maze_ready() const;
  [[nodiscard]] bool is_edit_state_clear(double now_s) const;
  [[nodiscard]] bool is_playfield_clear(double now_s) const;
  [[nodiscard]] bool is_ball_fresh_and_visible(double now_s) const;
  [[nodiscard]] bool is_ball_lost(double now_s) const;
  [[nodiscard]] bool is_platform_fresh(double now_s) const;
  [[nodiscard]] std::optional<std::string> platform_blocker(double now_s) const;
  [[nodiscard]] bool has_valid_route(double now_s) const;
  [[nodiscard]] bool is_route_for_current_maze(double now_s) const;
  [[nodiscard]] bool is_for_current_maze(const std::string& maze_id, const std::optional<Cell>& target_cell) const;
  [[nodiscard]] bool is_glove_connected(double now_s) const;
  [[nodiscard]] bool is_glove_lost(double now_s) const;
  [[nodiscard]] bool is_ball_in_start_cell() const;
  [[nodiscard]] bool is_time_up(double now_s) const;
  [[nodiscard]] bool is_game_running() const;
  [[nodiscard]] bool can_change_mode() const;

  // finish, progress, mode button
  void count_exit_frame(const msg::VisionBall& ball, double now_s);
  void refresh_ball_cell(double now_s);
  void update_progress();
  void count_mode_button(const Delivered<msg::PlatformState>& platform, double now_s);

  // warnings (IF-05, only in playing)
  void check_warnings(double now_s);
  void check_not_moving(double now_s);
  void check_away_from_exit(double now_s);
  void warn_if_held(msg::WarningKind kind, double held_s, double threshold_s, double now_s);
  void reset_warning_windows();

  // time and publishing
  [[nodiscard]] double elapsed_s(double now_s) const;
  void stop_clock(double now_s);
  void publish_state(double now_s);
  void publish_variables_spec();
  void restore_after_restart(const msg::GameState& previous);

  Publish publish_;
  Clock clock_;

  msg::State state_ = msg::State::kSetup;
  msg::Mode mode_ = msg::Mode::kGlove;
  std::optional<std::string> game_id_;
  std::optional<std::int64_t> game_id_second_;
  std::optional<std::string> maze_id_;
  msg::Result result_ = msg::Result::kNone;

  double elapsed_before_s_ = 0.0;
  std::optional<double> playing_since_s_;
  std::optional<Cell> cell_;
  std::optional<int> distance_to_exit_cells_;
  double progress_pct_ = 0.0;
  std::optional<int> start_distance_cells_;
  std::optional<int> best_distance_cells_;

  GameVariables variables_;
  // exit_hold_frames and time_limit_s are "next" variables (E.7): fixed for the game when it starts.
  double game_exit_hold_frames_ = variables_.exit_hold_frames;
  double game_time_limit_s_ = variables_.time_limit_s;
  bool has_published_spec_ = false;

  Input<msg::VisionBall> ball_{kBallMaxAgeMs};
  Input<msg::PlanRoute> route_{kRouteMaxAgeMs};
  Input<msg::VisionEditState> edit_state_{kEditStateMaxAgeMs};
  Input<msg::PlatformState> platform_{kPlatformStateMaxAgeMs};
  Input<msg::GloveState> glove_{kGloveStateMaxAgeMs};
  std::optional<msg::VisionMaze> maze_;
  std::optional<msg::PlanDistanceMap> distance_map_;
  bool is_vision_online_ = false;

  int exit_frames_ = 0;
  std::optional<double> last_ball_visible_s_;
  std::optional<double> last_glove_connected_s_;
  std::optional<int> mode_button_baseline_;
  std::optional<double> read_maze_requested_s_;
  std::optional<PendingClearEStop> clear_e_stop_;

  std::optional<StillWindow> still_window_;
  std::optional<double> away_since_s_;
  std::array<std::optional<double>, 2> last_warning_s_{};  // by WarningKind: not_moving, away_from_exit
};

}  // namespace ondos::control_station
