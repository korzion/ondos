#include "game_manager/game_manager.h"

#include <algorithm>
#include <cstddef>
#include <iostream>
#include <string>
#include <utility>
#include <vector>

#include "game_manager/game_id.h"
#include "game_manager/warning_rules.h"
#include "ondos/command_rules.h"
#include "ondos/generated/topics.h"
#include "ondos/variable_rules.h"

namespace ondos::control_station {
namespace {

constexpr double kFullProgressPct = 100.0;
constexpr std::string_view kVisionProgram = "vision";
constexpr int kUnreachableSteps = -1;
constexpr int kModeCount = 3;  // glove, ai, simple
constexpr double kMsPerS = 1000.0;
constexpr double kEStopConfirmS = constants::kEStopConfirmTimeoutMs / kMsPerS;
// The platform cannot say why it still reports the E-stop (e.g. the button is still pressed, IF-02).
constexpr std::string_view kStillInEStopReason = "the platform still reports the E-stop";
constexpr std::string_view kReplacedReason = "replaced by a newer clear_e_stop";
constexpr std::string_view kReplacedByEStopReason = "replaced by a newer e_stop";

// One log line on stdout; the launcher writes it to the program's log file.
void log_line(const std::string& text) { std::cout << kGameManagerProgram << ": " << text << std::endl; }

std::string text_of(std::string_view value) { return std::string(value); }

// D5 mode order: glove -> ai -> simple -> glove (the order of the Mode enum).
msg::Mode next_mode(msg::Mode mode, int presses) {
  return static_cast<msg::Mode>((static_cast<int>(mode) + presses) % kModeCount);
}

std::size_t warning_index(msg::WarningKind kind) { return static_cast<std::size_t>(kind); }

// Section 5.2 "a path to the exit exists": with a start cell, its distance must be reachable; without one
// (start_cell = null), at least one cell other than the exit must reach the exit.
bool has_path_to_exit(const msg::VisionMaze& maze, const msg::PlanDistanceMap& map) {
  if (maze.start_cell) {
    const auto row = static_cast<std::size_t>(maze.start_cell->row);
    const auto col = static_cast<std::size_t>(maze.start_cell->col);
    if (row >= map.steps.size() || col >= map.steps[row].size()) {
      return false;
    }
    return map.steps[row][col] > kUnreachableSteps;
  }
  return std::any_of(map.steps.begin(), map.steps.end(), [](const std::vector<int>& row) {
    return std::any_of(row.begin(), row.end(), [](int steps) { return steps > 0; });
  });
}

// The commands GameManager acts on, so it answers them (IF-07 "Acted on by"). read_maze is answered by Vision.
bool is_game_manager_command(msg::Command command) {
  switch (command) {
    case msg::Command::kStart:
    case msg::Command::kPause:
    case msg::Command::kResume:
    case msg::Command::kStop:
    case msg::Command::kNewGame:
    case msg::Command::kSetMode:
    case msg::Command::kEStop:
    case msg::Command::kClearEStop:
      return true;
    default:
      return false;
  }
}

std::string fault_text(msg::Fault fault) { return "platform fault " + text_of(msg::to_string(fault)); }

void append_blocker(std::string& blockers, std::string_view blocker) {
  if (!blockers.empty()) {
    blockers += "; ";
  }
  blockers += blocker;
}

// The texts joined into one reason, or empty when there are none.
std::optional<std::string> join_reasons(const std::vector<std::string>& reasons) {
  std::string joined;
  for (const std::string& reason : reasons) {
    append_blocker(joined, reason);
  }
  return joined.empty() ? std::nullopt : std::optional<std::string>(joined);
}

// cs/variables carries request_id next to the variables; absent or null means no reply (IF-07).
std::optional<std::string> request_id_of(const Json& message) {
  const auto request_id = message.find("request_id");
  if (request_id == message.end() || !request_id->is_string()) {
    return std::nullopt;
  }
  return request_id->get<std::string>();
}

}  // namespace

GameManager::GameManager(Publish publish, Clock clock, std::optional<msg::GameState> previous_state,
                         GameVariables variables)
    : publish_(std::move(publish)), clock_(std::move(clock)), variables_(std::move(variables)) {
  if (previous_state) {
    restore_after_restart(*previous_state);
  }
}

// ------------------------------------------------------------------ public interface (E.5)

void GameManager::on_command(const Delivered<msg::CsCommand>& command) {
  const double now_s = clock_();
  const Rejection rejection = run_command(command.message, command.envelope.timestamp_s, now_s);
  if (rejection) {
    log_line(text_of(msg::to_string(command.message.cmd)) + " refused: " + *rejection);
  }
  reply_to_command(command.message, rejection);
}

void GameManager::on_ball(const Delivered<msg::VisionBall>& ball) {
  const double now_s = clock_();
  ball_.receive(ball);
  if (ball.message.is_visible) {
    last_ball_visible_s_ = ball.envelope.timestamp_s;
  }
  // Pause rules first: a frame that arrives when the game must pause cannot finish it.
  update(now_s);
  if (state_ == msg::State::kPlaying) {
    count_exit_frame(ball.message, now_s);
  }
}

void GameManager::on_maze(const Delivered<msg::VisionMaze>& maze) {
  const double now_s = clock_();
  maze_ = maze.message;
  if (read_maze_requested_s_ && maze.envelope.timestamp_s >= *read_maze_requested_s_) {
    read_maze_requested_s_.reset();
  }
  if (maze.message.maze_id != maze_id_) {
    change_maze(maze.message.maze_id, now_s);
  }
  update(now_s);
}

void GameManager::on_route(const Delivered<msg::PlanRoute>& route) {
  route_.receive(route);
  update(clock_());
}

void GameManager::on_edit_state(const Delivered<msg::VisionEditState>& edit_state) {
  edit_state_.receive(edit_state);
  update(clock_());
}

void GameManager::on_platform_state(const Delivered<msg::PlatformState>& platform) {
  const double now_s = clock_();
  platform_.receive(platform);
  if (platform.message.is_e_stop) {
    enter_e_stop(now_s);
  } else {
    try_clear_e_stop(now_s);
  }
  count_mode_button(platform, now_s);
  update(now_s);
}

void GameManager::on_glove_state(const Delivered<msg::GloveState>& glove) {
  glove_.receive(glove);
  if (glove.message.is_connected) {
    last_glove_connected_s_ = glove.envelope.timestamp_s;
  }
  update(clock_());
}

void GameManager::tick(double now_s) {
  if (!has_published_spec_) {
    publish_variables_spec();
  }
  update(now_s);
  publish_state(now_s);
}

// setup -> ready needs plan/distance_map (section 5.2), so GameManager also reads it.
void GameManager::on_distance_map(const Delivered<msg::PlanDistanceMap>& distance_map) {
  distance_map_ = distance_map.message;
  update(clock_());
}

// Start and resume need sys/online/vision = true (section 5.3). Same signature as TopicHealthMonitor.on_online.
void GameManager::on_online(std::string_view program, bool is_online) {
  if (program != kVisionProgram) {
    return;
  }
  is_vision_online_ = is_online;
  update(clock_());
}

// E.6 says GameManager publishes game/variables_spec, so it also reads cs/variables/game, clamps the values and
// reports them back (IF-07).
// IF-07 (#367): the owner of the key answers done or rejected, with cmd = null. The checks are the shared rules
// (#266): a value of the wrong type rejects the whole message; a value outside its limits is clamped and named in the
// reason of done.
bool GameManager::on_variables(const Json& message) {
  const std::optional<std::string> request_id = request_id_of(message);
  const VariableChanges changes = check_variable_changes(kGameKey, message);
  if (changes.is_rejected()) {
    log_line("variables refused: " + changes.rejection);
    send_reply(request_id, std::nullopt, msg::ReplyResult::kRejected, changes.rejection);
    return false;
  }
  // IF-07 checks: a clamped value is logged as a warning, also when no request_id asks for a reply.
  if (!changes.limited.empty()) {
    log_line("warning: " + *join_reasons(changes.limited));
  }
  const Json previous_values = game_variables_json(variables_);
  variables_ = apply_variable_changes(variables_, changes.values);
  publish_variables_spec();
  send_reply(request_id, std::nullopt, msg::ReplyResult::kDone, join_reasons(changes.limited));
  return game_variables_json(variables_) != previous_values;
}

// ------------------------------------------------------------------ commands

GameManager::Rejection GameManager::run_command(const msg::CsCommand& command, double command_time_s,
                                                double now_s) {
  // The states of IF-07 come from the shared rules (#266). read_maze is not checked here: Vision answers it.
  if (is_game_manager_command(command.cmd) && !is_command_allowed(command.cmd, state_)) {
    return not_allowed();
  }
  switch (command.cmd) {
    case msg::Command::kStart:
      return handle_start(now_s);
    case msg::Command::kPause:
      return handle_pause(now_s);
    case msg::Command::kResume:
      return handle_resume(now_s);
    case msg::Command::kStop:
      return handle_stop(now_s);
    case msg::Command::kNewGame:
      return handle_new_game(now_s);
    case msg::Command::kSetMode:
      return handle_set_mode(command.mode, now_s);
    case msg::Command::kEStop:
      return handle_e_stop(now_s);
    case msg::Command::kClearEStop:
      return handle_clear_e_stop(command.request_id, command_time_s, now_s);
    case msg::Command::kReadMaze:
      handle_read_maze(command_time_s, now_s);
      return std::nullopt;
    default:
      // calibrate_camera, calibrate_glove and the replay commands are acted on by other programs (IF-07).
      return std::nullopt;
  }
}

GameManager::Rejection GameManager::handle_start(double now_s) {
  const std::string blockers = start_blockers(now_s);
  if (!blockers.empty()) {
    return blockers;
  }
  start_game(now_s);
  return std::nullopt;
}

GameManager::Rejection GameManager::handle_pause(double now_s) {
  pause(now_s, "operator pause");
  return std::nullopt;
}

GameManager::Rejection GameManager::handle_resume(double now_s) {
  const std::string blockers = resume_blockers(now_s);
  if (!blockers.empty()) {
    return blockers;
  }
  continue_game(now_s);
  return std::nullopt;
}

GameManager::Rejection GameManager::handle_stop(double now_s) {
  finish(now_s, msg::Result::kStopped);
  return std::nullopt;
}

GameManager::Rejection GameManager::handle_new_game(double now_s) {
  enter_ready(now_s);
  return std::nullopt;
}

GameManager::Rejection GameManager::handle_set_mode(std::optional<msg::Mode> mode, double now_s) {
  if (!mode) {
    return std::string("no mode given");
  }
  change_mode(*mode, now_s);
  return std::nullopt;
}

// e_stop is allowed in any state (IF-07), also when GameManager is already in e_stop. A waiting clear_e_stop ends here:
// a platform/state sent before the ESP32 handled this e_stop must not clear it (#376 review).
GameManager::Rejection GameManager::handle_e_stop(double now_s) {
  if (clear_e_stop_) {
    end_clear_e_stop(msg::ReplyResult::kFailed, std::string(kReplacedByEStopReason));
  }
  enter_e_stop(now_s);
  return std::nullopt;
}

GameManager::Rejection GameManager::handle_clear_e_stop(const std::optional<std::string>& request_id,
                                                       double command_time_s, double now_s) {
  // Only one request waits; the older one gets its last reply, so the app does not wait for it.
  if (clear_e_stop_) {
    end_clear_e_stop(msg::ReplyResult::kFailed, std::string(kReplacedReason));
  }
  clear_e_stop_ = PendingClearEStop{command_time_s, now_s + kEStopConfirmS, request_id};
  try_clear_e_stop(now_s);
  return std::nullopt;
}

// read_maze is acted on by Vision; GameManager only leaves ready (section 5.2). After a read_maze in setup or ready,
// the maze already known no longer counts: setup waits for a vision/maze published after the command, otherwise it
// would go straight back to ready with the old scan. No timeout: Vision publishes vision/maze after every validated
// scan, and a failed scan shows in edit_state.
void GameManager::handle_read_maze(double command_time_s, double now_s) {
  if (state_ != msg::State::kSetup && state_ != msg::State::kReady) {
    return;
  }
  read_maze_requested_s_ = command_time_s;
  set_state(msg::State::kSetup, now_s);
}

// IF-07 (#367): a command that finishes at once gets done or rejected. clear_e_stop gets accepted while it waits for
// the platform, then done or failed from try_clear_e_stop or expire_clear_e_stop; a clear at once got done there.
void GameManager::reply_to_command(const msg::CsCommand& command, const Rejection& rejection) {
  if (!is_game_manager_command(command.cmd)) {
    return;
  }
  if (rejection) {
    send_reply(command.request_id, command.cmd, msg::ReplyResult::kRejected, rejection);
    return;
  }
  if (command.cmd == msg::Command::kClearEStop) {
    if (clear_e_stop_) {
      send_reply(command.request_id, command.cmd, msg::ReplyResult::kAccepted, std::nullopt);
    }
    return;
  }
  send_reply(command.request_id, command.cmd, msg::ReplyResult::kDone, std::nullopt);
}

// Bus fix 2 (IF-07): only a message with a request_id is answered, on sys/reply/game_manager.
void GameManager::send_reply(const std::optional<std::string>& request_id, std::optional<msg::Command> cmd,
                             msg::ReplyResult result, const std::optional<std::string>& reason) {
  if (!request_id) {
    return;
  }
  msg::SysReply answer;
  answer.request_id = *request_id;
  answer.cmd = cmd;
  answer.result = result;
  answer.reason = reason;
  publish_(topics::sys_reply(kGameManagerProgram), message_fields(answer));
}

// ------------------------------------------------------------------ transitions

void GameManager::enter_ready(double now_s) {
  game_id_second_ = next_game_id_second(now_s, game_id_second_);
  game_id_ = make_game_id(*game_id_second_);
  result_ = msg::Result::kNone;
  elapsed_before_s_ = 0.0;
  playing_since_s_.reset();
  progress_pct_ = 0.0;
  start_distance_cells_.reset();
  best_distance_cells_.reset();
  set_state(msg::State::kReady, now_s);
}

void GameManager::start_game(double now_s) {
  game_exit_hold_frames_ = variables_.exit_hold_frames;
  game_time_limit_s_ = variables_.time_limit_s;
  last_warning_s_ = {};
  continue_game(now_s);
}

// Enter playing from ready (start) or paused (resume).
void GameManager::continue_game(double now_s) {
  playing_since_s_ = now_s;
  reset_warning_windows();
  set_state(msg::State::kPlaying, now_s);
}

void GameManager::pause(double now_s, const std::string& reason) {
  stop_clock(now_s);
  log_line("paused: " + reason);
  set_state(msg::State::kPaused, now_s);
}

void GameManager::finish(double now_s, msg::Result result) {
  stop_clock(now_s);
  result_ = result;
  set_state(msg::State::kFinished, now_s);
}

void GameManager::enter_e_stop(double now_s) {
  if (state_ == msg::State::kEStop) {
    return;
  }
  if (is_game_running()) {
    result_ = msg::Result::kAborted;
  }
  stop_clock(now_s);
  set_state(msg::State::kEStop, now_s);
}

// e_stop -> setup once a platform/state newer than clear_e_stop shows is_e_stop = false (section 5.2).
// IF-07 (agreed in #367, replaces the #97 assumption): a clear_e_stop sent while the platform still reports the
// E-stop waits E_STOP_CONFIRM_TIMEOUT_MS, then fails and is forgotten; GameManager stays in e_stop until a new one.
void GameManager::try_clear_e_stop(double now_s) {
  expire_clear_e_stop(now_s);
  if (state_ != msg::State::kEStop || !clear_e_stop_ || !platform_.message) {
    return;
  }
  if (platform_.timestamp_s <= clear_e_stop_->command_time_s || platform_.message->is_e_stop) {
    return;
  }
  end_clear_e_stop(msg::ReplyResult::kDone, std::nullopt);
  result_ = msg::Result::kNone;
  set_state(msg::State::kSetup, now_s);
}

void GameManager::expire_clear_e_stop(double now_s) {
  if (!clear_e_stop_ || now_s < clear_e_stop_->deadline_s) {
    return;
  }
  log_line("clear_e_stop failed: " + text_of(kStillInEStopReason));
  end_clear_e_stop(msg::ReplyResult::kFailed, std::string(kStillInEStopReason));
}

void GameManager::end_clear_e_stop(msg::ReplyResult result, const std::optional<std::string>& reason) {
  send_reply(clear_e_stop_->request_id, msg::Command::kClearEStop, result, reason);
  clear_e_stop_.reset();
}

void GameManager::change_maze(const std::string& maze_id, double now_s) {
  const bool had_maze = maze_id_.has_value();
  maze_id_ = maze_id;
  // Section 5.5 / IF-04: after a maze change the progress baseline and the exit counter start again.
  start_distance_cells_.reset();
  best_distance_cells_.reset();
  exit_frames_ = 0;
  // Section 5.2: a new maze_id in ready is handled like read_maze: ready -> setup -> ready with a new game_id.
  if (state_ == msg::State::kReady && had_maze) {
    set_state(msg::State::kSetup, now_s);
  }
  // A new maze while playing cannot come without a hand in the playfield; pause to be safe.
  if (state_ == msg::State::kPlaying) {
    pause(now_s, "maze changed during play");
  }
}

void GameManager::change_mode(msg::Mode mode, double now_s) {
  if (mode == mode_) {
    return;
  }
  mode_ = mode;
  publish_state(now_s);
}

void GameManager::set_state(msg::State next, double now_s) {
  if (next == state_) {
    return;
  }
  log_line(text_of(msg::to_string(state_)) + " -> " + text_of(msg::to_string(next)));
  state_ = next;
  // ASSUMPTION (#98): the exit count starts again on every state change, so on-exit frames before a pause do not
  // count after resume. Section 5 and IF-05 only say the frames are counted in playing.
  exit_frames_ = 0;
  publish_state(now_s);
}

std::string GameManager::not_allowed() const { return "not allowed in " + text_of(msg::to_string(state_)); }

// ------------------------------------------------------------------ rules run on every message and tick

void GameManager::update(double now_s) {
  expire_clear_e_stop(now_s);
  refresh_ball_cell(now_s);
  if (state_ == msg::State::kSetup) {
    try_enter_ready(now_s);
  }
  if (state_ == msg::State::kPlaying) {
    check_playing(now_s);
  }
}

void GameManager::try_enter_ready(double now_s) {
  if (read_maze_requested_s_) {
    return;
  }
  if (is_maze_ready()) {
    enter_ready(now_s);
  }
}

void GameManager::check_playing(double now_s) {
  if (const auto reason = pause_reason(now_s)) {
    pause(now_s, *reason);
    return;
  }
  if (is_time_up(now_s)) {
    finish(now_s, msg::Result::kTimeout);
    return;
  }
  update_progress();
  check_warnings(now_s);
}

// Section 5.2, playing -> paused. Empty while the game may go on.
std::optional<std::string> GameManager::pause_reason(double now_s) const {
  if (!is_edit_state_clear(now_s)) {
    return std::string("playfield not clear or edit_state stale");
  }
  if (is_ball_lost(now_s)) {
    return std::string("ball lost");
  }
  if (!is_platform_fresh(now_s)) {
    return std::string("platform/state lost");
  }
  if (platform_.message->fault != msg::Fault::kNone) {
    return fault_text(platform_.message->fault);
  }
  if (mode_ == msg::Mode::kGlove && is_glove_lost(now_s)) {
    return std::string("glove lost");
  }
  return std::nullopt;
}

// Section 5.3 resume rule. Each entry is one missing condition, for the log and the reply.
std::string GameManager::resume_blockers(double now_s) const {
  std::string blockers;
  if (!is_playfield_clear(now_s)) {
    append_blocker(blockers, "playfield not clear");
  }
  if (!is_ball_fresh_and_visible(now_s)) {
    append_blocker(blockers, "ball not visible");
  }
  if (const auto blocker = platform_blocker(now_s)) {
    append_blocker(blockers, *blocker);
  }
  if (!has_valid_route(now_s)) {
    append_blocker(blockers, "no fresh valid route for the current maze");
  }
  if (mode_ == msg::Mode::kGlove && !is_glove_connected(now_s)) {
    append_blocker(blockers, "glove not connected");
  }
  return blockers;
}

// Section 5.2 start: ball in the start cell, playfield clear, glove connected in glove mode. Start also needs the
// other resume conditions (fresh ball, platform and route), because a game started without them would pause at once,
// and IF-04 says a missing route blocks start.
std::string GameManager::start_blockers(double now_s) const {
  std::string blockers = resume_blockers(now_s);
  if (!is_ball_in_start_cell()) {
    append_blocker(blockers, "ball not in the start cell");
  }
  return blockers;
}

// ------------------------------------------------------------------ conditions

bool GameManager::is_maze_ready() const {
  if (!maze_ || !distance_map_ || !is_for_current_maze(distance_map_->maze_id, distance_map_->target_cell)) {
    return false;
  }
  return has_path_to_exit(*maze_, *distance_map_);
}

bool GameManager::is_edit_state_clear(double now_s) const {
  return edit_state_.freshness.is_fresh(now_s) && edit_state_.message->state == msg::EditState::kClear;
}

bool GameManager::is_playfield_clear(double now_s) const { return is_edit_state_clear(now_s) && is_vision_online_; }

bool GameManager::is_ball_fresh_and_visible(double now_s) const {
  return ball_.freshness.is_fresh(now_s) && ball_.message->is_visible;
}

// IF-05: lost longer than ball_lost_pause_s; no vision/ball message at all counts as lost.
bool GameManager::is_ball_lost(double now_s) const {
  if (!last_ball_visible_s_) {
    return true;
  }
  return now_s - *last_ball_visible_s_ >= variables_.ball_lost_pause_s;
}

bool GameManager::is_platform_fresh(double now_s) const { return platform_.freshness.is_fresh(now_s); }

// Empty while the platform allows a game. A stale message says nothing about the fault or the E-stop now.
std::optional<std::string> GameManager::platform_blocker(double now_s) const {
  if (!is_platform_fresh(now_s)) {
    return std::string("no fresh platform/state");
  }
  if (platform_.message->is_e_stop) {
    return std::string("platform in e-stop");
  }
  if (platform_.message->fault != msg::Fault::kNone) {
    return fault_text(platform_.message->fault);
  }
  return std::nullopt;
}

bool GameManager::has_valid_route(double now_s) const {
  if (!route_.freshness.is_fresh(now_s) || route_.message->status != msg::RouteStatus::kValid || !maze_) {
    return false;
  }
  return is_for_current_maze(route_.message->maze_id, route_.message->target_cell) && distance_map_ &&
         is_for_current_maze(distance_map_->maze_id, distance_map_->target_cell);
}

bool GameManager::is_route_for_current_maze(double now_s) const {
  return route_.freshness.is_fresh(now_s) && maze_ &&
         is_for_current_maze(route_.message->maze_id, route_.message->target_cell);
}

// IF-04, change row 16: planning data counts only for the maze and the target of the latest vision/maze, so a route
// built before a set_target is not used.
bool GameManager::is_for_current_maze(const std::string& maze_id, const std::optional<Cell>& target_cell) const {
  return maze_id == maze_->maze_id && target_cell == maze_->target_cell;
}

// glove/state is_connected (on_glove_state, as in E.5) decides, not platform/state is_glove_connected; both carry the
// same 300 ms rule from the bridge.
bool GameManager::is_glove_connected(double now_s) const {
  return glove_.freshness.is_fresh(now_s) && glove_.message->is_connected;
}

bool GameManager::is_glove_lost(double now_s) const {
  if (!last_glove_connected_s_) {
    return true;
  }
  return now_s - *last_glove_connected_s_ >= variables_.glove_lost_pause_s;
}

// IF-04: if start_cell is null, the ball may start in any cell.
bool GameManager::is_ball_in_start_cell() const {
  if (!cell_) {
    return false;
  }
  const std::optional<Cell> start = maze_ ? maze_->start_cell : std::nullopt;
  return !start || *start == *cell_;
}

bool GameManager::is_time_up(double now_s) const {
  return game_time_limit_s_ > 0.0 && elapsed_s(now_s) >= game_time_limit_s_;
}

bool GameManager::is_game_running() const {
  return state_ == msg::State::kPlaying || state_ == msg::State::kPaused;
}

// The mode button works where set_mode is allowed (D5).
bool GameManager::can_change_mode() const { return is_command_allowed(msg::Command::kSetMode, state_); }

// ------------------------------------------------------------------ finish, progress, mode button

// IF-05: counted on every vision/ball message in playing; a false frame resets the count.
void GameManager::count_exit_frame(const msg::VisionBall& ball, double now_s) {
  exit_frames_ = ball.is_on_exit ? exit_frames_ + 1 : 0;
  if (exit_frames_ >= game_exit_hold_frames_) {
    finish(now_s, msg::Result::kCompleted);
  }
}

// game/state cell and distance_to_exit_cells, taken from the latest plan/route (Vision's ball_cell and distance) when
// it is fresh, matches the active maze and the ball is visible; otherwise they are null (unknown). GameManager has no
// maze geometry of its own.
void GameManager::refresh_ball_cell(double now_s) {
  const bool is_usable = is_route_for_current_maze(now_s) && is_ball_fresh_and_visible(now_s);
  cell_ = is_usable ? route_.message->ball_cell : std::nullopt;
  distance_to_exit_cells_ = is_usable ? route_.message->distance_to_exit_cells : std::nullopt;
}

// progress_pct = 100 x (1 - distance now / distance at start), clamped; frozen while the distance is unknown.
void GameManager::update_progress() {
  if (!distance_to_exit_cells_) {
    return;
  }
  if (!start_distance_cells_) {
    start_distance_cells_ = distance_to_exit_cells_;
  }
  if (*start_distance_cells_ <= 0) {
    return;
  }
  const double pct = kFullProgressPct * (1.0 - static_cast<double>(*distance_to_exit_cells_) /
                                                   static_cast<double>(*start_distance_cells_));
  progress_pct_ = std::clamp(pct, 0.0, kFullProgressPct);
}

// IF-05 mode button: the first value sets the baseline; a higher value in setup / ready with fresh platform/state
// moves the mode forward once per press; a lower value is an ESP32 restart.
void GameManager::count_mode_button(const Delivered<msg::PlatformState>& platform, double now_s) {
  const std::optional<int> baseline = mode_button_baseline_;
  const int presses = platform.message.mode_button_presses;
  mode_button_baseline_ = presses;
  if (!baseline || presses <= *baseline) {
    return;
  }
  if (!can_change_mode() || !is_platform_fresh(now_s)) {
    return;
  }
  change_mode(next_mode(mode_, presses - *baseline), now_s);
}

// ------------------------------------------------------------------ warnings (IF-05, only in playing)

void GameManager::check_warnings(double now_s) {
  // IF-04 vision/ball reader table: while the ball data is missing, warnings pause.
  // ASSUMPTION (#188): the windows start again when the ball is back, as after resume.
  if (!is_ball_fresh_and_visible(now_s)) {
    reset_warning_windows();
    return;
  }
  check_not_moving(now_s);
  check_away_from_exit(now_s);
}

// not_moving: the ball stays within not_moving_radius_mm of the window start for not_moving_time_s.
void GameManager::check_not_moving(double now_s) {
  const BoardPoint ball{ball_.message->x_mm, ball_.message->y_mm};
  if (!still_window_ || distance_mm(still_window_->centre, ball) > variables_.not_moving_radius_mm) {
    still_window_ = StillWindow{ball, now_s};
    return;
  }
  warn_if_held(msg::WarningKind::kNotMoving, now_s - still_window_->since_s, variables_.not_moving_time_s, now_s);
}

// away_from_exit: the distance stays larger than the best of this game for away_hold_time_s.
void GameManager::check_away_from_exit(double now_s) {
  if (!distance_to_exit_cells_) {
    away_since_s_.reset();
    return;
  }
  if (!best_distance_cells_ || *distance_to_exit_cells_ <= *best_distance_cells_) {
    best_distance_cells_ = distance_to_exit_cells_;
    away_since_s_.reset();
    return;
  }
  if (!away_since_s_) {
    away_since_s_ = now_s;
  }
  warn_if_held(msg::WarningKind::kAwayFromExit, now_s - *away_since_s_, variables_.away_hold_time_s, now_s);
}

// Publishes the warning once the threshold is passed, at most every warning_cooldown_s per kind.
// ASSUMPTION (agreed in #100): while the hold lasts the warning repeats each warning_cooldown_s; IF-05 only says
// "repeated at most every warning_cooldown_s", and E.7 calls it the minimum time between repeated warnings.
void GameManager::warn_if_held(msg::WarningKind kind, double held_s, double threshold_s, double now_s) {
  if (held_s < threshold_s) {
    return;
  }
  std::optional<double>& last_s = last_warning_s_[warning_index(kind)];
  if (last_s && now_s - *last_s < variables_.warning_cooldown_s) {
    return;
  }
  last_s = now_s;
  msg::GameWarning warning;
  warning.kind = kind;
  warning.intensity_pct = warning_intensity_pct(held_s - threshold_s, threshold_s);
  publish_(topics::kGameWarning, message_fields(warning));
}

// "Time and warnings are frozen" in paused: the still and away windows start again when play continues, so no
// warning fires right after resume. ASSUMPTION (#188): "frozen" is read as "start again", not as "go on from where
// they stopped"; the cooldown of each kind goes on.
void GameManager::reset_warning_windows() {
  still_window_.reset();
  away_since_s_.reset();
}

// ------------------------------------------------------------------ time and publishing

double GameManager::elapsed_s(double now_s) const {
  const double running_s = playing_since_s_ ? std::max(0.0, now_s - *playing_since_s_) : 0.0;
  return elapsed_before_s_ + running_s;
}

void GameManager::stop_clock(double now_s) {
  elapsed_before_s_ = elapsed_s(now_s);
  playing_since_s_.reset();
}

void GameManager::publish_state(double now_s) {
  msg::GameState state;
  state.state = state_;
  state.mode = mode_;
  state.game_id = game_id_;
  state.maze_id = maze_id_;
  state.elapsed_s = elapsed_s(now_s);
  state.cell = cell_;
  state.distance_to_exit_cells = distance_to_exit_cells_;
  state.progress_pct = progress_pct_;
  state.result = result_;
  publish_(topics::kGameState, message_fields(state));
}

void GameManager::publish_variables_spec() {
  has_published_spec_ = true;
  publish_(topics::variables_spec(kGameKey), message_fields(build_variables_spec(variables_)));
}

// Section 5.4: after a restart the retained playing is not trusted; the old game becomes aborted and GameManager
// starts in setup. The mode of the previous run is kept, and the old game_id stays in game/state with
// result = aborted until the next game enters ready.
void GameManager::restore_after_restart(const msg::GameState& previous) {
  mode_ = previous.mode;
  game_id_ = previous.game_id;
  if (previous.state == msg::State::kPlaying || previous.state == msg::State::kPaused) {
    result_ = msg::Result::kAborted;
  }
}

}  // namespace ondos::control_station
