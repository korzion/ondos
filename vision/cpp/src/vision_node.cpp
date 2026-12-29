#include "ondos/vision/vision_node.h"

#include <chrono>
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <utility>

#include "maze_copy.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "ondos/vision/command_rules.h"
#include "ondos/vision/edit_detector.h"
#include "ondos/vision/variables_file.h"

namespace ondos::vision {
namespace {

const cv::Size kEditFrameSizePx(kEditFrameWidthPx, kEditFrameHeightPx);

std::chrono::milliseconds timer_period(double period_s) {
  return std::chrono::milliseconds(static_cast<std::int64_t>(std::lround(period_s * 1000.0)));
}

void log_info(const std::string& text) { std::clog << "vision: " << text << std::endl; }
void log_warning(const std::string& text) { std::cerr << "vision: " << text << std::endl; }

std::optional<std::string> request_id_of(const Json& message) {
  const auto field = message.find("request_id");
  if (field == message.end() || !field->is_string()) {
    return std::nullopt;
  }
  return field->get<std::string>();
}

// The texts of the values that were limited to their range, for the reason of a done reply (IF-07).
std::optional<std::string> joined(const std::vector<std::string>& texts) {
  if (texts.empty()) {
    return std::nullopt;
  }
  std::string text = texts.front();
  for (std::size_t i = 1; i < texts.size(); ++i) {
    text += "; " + texts[i];
  }
  return text;
}

bool has_exposure_change(const std::vector<std::string>& changed) {
  for (const std::string& name : changed) {
    if (name == "exposure" || name == "gain") {
      return true;
    }
  }
  return false;
}

msg::VisionBall ball_fields(const BallState& ball, double age_ms, bool is_on_exit) {
  msg::VisionBall fields;
  fields.x_mm = ball.x_mm;
  fields.y_mm = ball.y_mm;
  fields.vx_mm_s = ball.vx_mm_s;
  fields.vy_mm_s = ball.vy_mm_s;
  fields.is_visible = ball.is_visible;
  fields.is_predicted = ball.is_predicted;
  fields.is_on_exit = is_on_exit;
  fields.frame_age_ms = age_ms;
  fields.meas_x_mm = ball.meas_x_mm;
  fields.meas_y_mm = ball.meas_y_mm;
  return fields;
}

// The ball while the camera is lost: not visible and at rest, at its last known position (IF-04).
BallState lost_ball(BallState last_ball) {
  last_ball.vx_mm_s = 0.0;
  last_ball.vy_mm_s = 0.0;
  last_ball.is_visible = false;
  last_ball.is_predicted = false;
  last_ball.meas_x_mm.reset();
  last_ball.meas_y_mm.reset();
  return last_ball;
}

// vision/maze: the maze file fields and where the maze came from (IF-04).
Json maze_fields(const MazeGrid& maze, msg::MazeSource source, std::optional<Cell> target_cell) {
  Json fields = maze.to_json();
  fields["target_cell"] = target_cell ? Json{{"row", target_cell->row}, {"col", target_cell->col}} : Json(nullptr);
  fields["source"] = std::string(msg::to_string(source));
  return fields;
}

Json distance_map_fields(const MazeGrid& maze, const DistanceMap& steps, std::optional<Cell> target_cell) {
  msg::PlanDistanceMap fields;
  fields.maze_id = maze.maze_id();
  fields.rows = maze.rows();
  fields.cols = maze.cols();
  fields.target_cell = target_cell;
  fields.steps = steps;
  return message_fields(fields);
}

}  // namespace

VisionNode::VisionNode(EventLoop& loop, const VisionConfig& config, VisionVariables& variables, Publish publish,
                       VisionNodeOptions options)
    : loop_(loop),
      config_(config),
      variables_(variables),
      publish_(std::move(publish)),
      options_(std::move(options)),
      calibrator_(config_),
      ball_tracker_(variables_, calibrator_),
      event_detector_(variables_),
      maze_scan_path_(MazeReader(config_.maze_grid, variables_, calibrator_),
                      [this] { return calibrator_.is_plate_level(); }, options_.maze_files_dir, now_s),
      edit_monitor_(edit_settings_from(variables_), calibrator_.plate_size_mm(),
                    EditMonitorActions{
                        [this](const msg::VisionEditState& fields) {
                          run_in_loop([this, fields] { publish_edit_state(fields); });
                        },
                        [this] { run_in_loop([this] { start_automatic_scan(); }); },
                        [this] { run_in_loop([this] { cancel_scan(); }); },
                        [this] { run_in_loop([this] { stop_routes(); }); },
                    },
                    now_s, calibrator_.marker_corners_mm()),
      overlay_renderer_(calibrator_, variables_, now_s),
      camera_search_(options_.camera_index),
      grabber_(loop_, CameraSettings{config_.frame_width_px, config_.frame_height_px, config_.camera_fps_hz},
               [this](const cv::Mat& frame, double t_arrival_s) { on_frame(frame, t_arrival_s); },
               options_.open_camera, options_.is_camera_opening_threaded) {}

VisionNode::~VisionNode() { stop(); }

void VisionNode::start() {
  if (options_.record_dir) {
    grabber_.start_recording(*options_.record_dir);
  }
  if (options_.clip_dir) {
    if (!grabber_.open_clip(*options_.clip_dir)) {
      throw std::runtime_error("cannot open the clip in " + options_.clip_dir->u8string());
    }
  } else {
    open_camera_if_due();
  }
  publish_variables_spec();
  if (options_.is_edit_monitor_threaded) {
    edit_monitor_.start();
  } else {
    process_edit_monitor_in_loop();  // its first state, as start() publishes it
    timers_.push_back(loop_.call_every(timer_period(kWakePeriodS), [this] { process_edit_monitor_in_loop(); }));
  }
  publish_status();
  timers_.push_back(loop_.call_every(timer_period(kStatusPeriodS), [this] { publish_status(); }));
  timers_.push_back(loop_.call_every(timer_period(kLostCameraBallPeriodS), [this] { check_missing_frames(); }));
}

void VisionNode::stop() {
  for (const EventLoop::TimerId timer : timers_) {
    loop_.cancel(timer);
  }
  timers_.clear();
  edit_monitor_.stop();
  grabber_.close();
}

// ------------------------------------------------------------ inputs

void VisionNode::on_frame(const cv::Mat& frame, double t_arrival_s) {
  if (!is_frame_of_our_camera(frame)) {
    return;
  }
  last_frame_s_ = t_arrival_s;
  last_frame_ = frame;
  calibrator_.update(frame);
  calibrate_at_start_up(frame);
  // A running maze scan comes right after the calibration, so that a new maze and ball size already apply to the ball
  // and route of this frame.
  feed_maze_scan(frame);
  const BallState ball = ball_tracker_.update(frame, t_arrival_s);
  const EventDetection detection = detect_events(ball);
  publish_ball_sample(ball, frame_age_ms(t_arrival_s, now_s()), detection.is_on_exit);
  publish_events(detection.wall_hits);
  submit_edit_frame(frame, ball);
  frame_stats_.record_frame(t_arrival_s, now_s());
  // Last, so that the overlay never delays vision/ball and plan/route (C-R2).
  publish_image_if_due(frame, ball, detection.is_on_exit);
  stop_at_the_end_of_the_clip();
}

void VisionNode::on_command(const Delivered<msg::CsCommand>& command) {
  const msg::Command cmd = command.message.cmd;
  if (!is_vision_command(cmd)) {
    return;
  }
  const std::optional<std::string>& request_id = command.message.request_id;
  if (!is_command_allowed(cmd, game_state_, now_s())) {
    log_warning(std::string(msg::to_string(cmd)) + " refused in game state " +
                std::string(msg::to_string(game_state_->message.state)));
    reply(request_id, cmd, msg::ReplyResult::kRejected, std::string(kReasonWrongState));
    return;
  }
  if (cmd == msg::Command::kSetTarget) {
    set_target(request_id, command.message.target_cell);
    return;
  }
  if (last_frame_.empty()) {
    reply(request_id, cmd, msg::ReplyResult::kRejected, std::string(kReasonNoFrame));
    return;
  }
  reply(request_id, cmd, msg::ReplyResult::kAccepted);
  if (cmd == msg::Command::kReadMaze) {
    if (request_id) {
      scan_request_ids_.push_back(*request_id);
    }
    start_manual_scan();
    return;
  }
  if (const std::optional<std::string> error = calibrate(last_frame_, "calibrate_camera")) {
    reply(request_id, cmd, msg::ReplyResult::kFailed, *error);
    return;
  }
  is_calibrated_once_ = true;
  reply(request_id, cmd, msg::ReplyResult::kDone);
}

void VisionNode::on_variables(const Json& message) {
  const std::optional<std::string> request_id = request_id_of(message);
  const VariablesUpdate update = variables_.apply(message);
  if (update.is_rejected()) {
    reply(request_id, std::nullopt, msg::ReplyResult::kRejected, update.rejection);
    return;
  }
  if (has_exposure_change(update.changed)) {
    apply_exposure();
  }
  if (options_.variables_file) {
    if (const std::optional<std::string> warning = save_variables_file(*options_.variables_file, variables_)) {
      log_warning(*warning);
    }
  }
  publish_variables_spec();
  reply(request_id, std::nullopt, msg::ReplyResult::kDone, joined(update.limited));
}

void VisionNode::on_game_state(const Delivered<msg::GameState>& game_state) { game_state_ = game_state; }

// ------------------------------------------------------------ frame source and timers

void VisionNode::open_camera_if_due() {
  const std::optional<int> camera_index = camera_search_.camera_to_open(now_s());
  if (!camera_index) {
    return;
  }
  grabber_.set_recording_paused(camera_search_.is_searching());
  grabber_.open(*camera_index, [this, index = *camera_index](bool is_open) { on_camera_opened(index, is_open); });
}

void VisionNode::on_camera_opened(int camera_index, bool is_open) {
  camera_search_.opening_ended(is_open, now_s());
  if (!is_open) {
    log_warning("camera " + std::to_string(camera_index) + " cannot be opened; the next try is in 1 s");
    return;
  }
  log_info("camera " + std::to_string(camera_index) + " opened" +
           (camera_search_.is_searching() ? "; looking for the markers of the plate" : ""));
  apply_exposure();
}

bool VisionNode::is_frame_of_our_camera(const cv::Mat& frame) {
  if (!camera_search_.is_searching()) {
    camera_search_.frame_used();
    return true;
  }
  if (!camera_search_.candidate_frame(calibrator_.sees_all_markers(frame), now_s())) {
    return false;
  }
  log_info("the camera that sees the plate is back");
  grabber_.set_recording_paused(false);
  return true;
}

void VisionNode::apply_exposure() {
  grabber_.set_exposure(variables_.get("exposure").get<double>(), variables_.get("gain").get<double>());
}

bool VisionNode::is_camera_ok(double now_s) const {
  return last_frame_s_ && now_s - *last_frame_s_ < kCameraLostTimeoutS;
}

// C.8: while the camera is lost, it is searched (CameraSearch), a running scan ends, and vision/ball is still published,
// with is_visible = false.
// ASSUMPTION (#47): C.8 names a failed read() or no frame for 1 s. The camera counts as lost after kCameraLostTimeoutS,
// as in vision/status, so that one missing frame does not hide the ball. Until then nothing is published.
void VisionNode::check_missing_frames() {
  const double now = now_s();
  if (is_camera_ok(now)) {
    return;
  }
  if (!options_.clip_dir) {
    open_camera_if_due();
  }
  fail_scan_of_a_lost_camera();
  if (last_ball_) {
    publish_ball_sample(lost_ball(*last_ball_), kNoFrameAgeMs, false);  // a ball that is not visible is never on exit
  }
}

void VisionNode::publish_status() {
  const double now = now_s();
  msg::VisionStatus status;
  status.fps_hz = frame_stats_.fps_hz(now);
  status.frame_age_ms = frame_stats_.mean_frame_age_ms(now);
  status.is_camera_ok = is_camera_ok(now);
  status.is_calibrated = calibrator_.is_calibrated();
  status.markers_found = calibrator_.markers_found();
  status.reprojection_error_mm = calibrator_.reprojection_error_mm();
  status.maze_match = maze_match_;
  status.cpu_pct = cpu_meter_.sample_pct();
  publish_(topics::kVisionStatus, message_fields(status));
}

// ------------------------------------------------------------ per frame

// IF-04: "Vision also runs it once by itself at start-up." On the first frame with all 4 markers; a failed try is
// logged and repeated on a later frame, without blocking the loop.
void VisionNode::calibrate_at_start_up(const cv::Mat& frame) {
  const double now = now_s();
  if (is_calibrated_once_ || now < next_start_up_calibration_s_ || calibrator_.markers_found() != kMarkerCount) {
    return;
  }
  next_start_up_calibration_s_ = now + kStartUpCalibrationRetryS;
  const std::optional<std::string> error = calibrate(frame, "start-up calibration");
  is_calibrated_once_ = !error;
}

std::optional<std::string> VisionNode::calibrate(const cv::Mat& frame, std::string_view name) {
  try {
    const Calibration calibration = calibrator_.calibrate(frame);
    log_info(std::string(name) + " done: reprojection_error_mm=" + std::to_string(calibration.reprojection_error_mm) +
             " camera_height_mm=" + std::to_string(calibration.camera_height_mm));
    return std::nullopt;
  } catch (const NotCalibratedError& error) {
    log_warning(std::string(name) + " failed: " + error.what());
    return std::string(error.what());
  }
}

void VisionNode::feed_maze_scan(const cv::Mat& frame) {
  if (const std::optional<ScanOutcome> outcome = maze_scan_path_.feed(frame, target_cell_)) {
    use_scan_outcome(*outcome);
  }
}

// is_on_exit and the wall hits of this ball sample; without a valid maze there is no exit and no wall.
EventDetection VisionNode::detect_events(const BallState& ball) {
  if (!maze_) {
    return {};
  }
  return event_detector_.update(ball, *maze_, target_cell_);
}

// vision/ball for a ball sample whose frame is age_ms old, then the plan/route that answers it.
void VisionNode::publish_ball_sample(const BallState& ball, double age_ms, bool is_on_exit) {
  last_ball_ = ball;
  if (ball.is_visible) {
    last_visible_ball_ = ball;
  }
  if (calibrator_.is_calibrated()) {
    has_seen_markers_ = true;
  }
  if (!has_seen_markers_) {
    return;  // IF-04: vision/ball is not published until the markers have been seen once
  }
  const Json ball_message = publish_(topics::kVisionBall, message_fields(ball_fields(ball, age_ms, is_on_exit)));
  publish_route(ball, ball_message.at("seq").get<std::int64_t>());
}

// plan/route for the ball sample that was published as vision/ball with this seq.
void VisionNode::publish_route(const BallState& ball, std::int64_t ball_seq) {
  const std::optional<std::string> maze_id = path_planner_.maze_id();
  overlay_extras_.route_points_mm.clear();
  if (!maze_id) {
    // ASSUMPTION (#47): plan/route is published "while a valid maze exists" and its maze_id cannot be null, so nothing
    // is published without a maze. Its readers then see the route missing.
    return;
  }
  const Route route = path_planner_.route(ball);
  overlay_extras_.route_points_mm = route.target_points_mm;
  msg::PlanRoute fields;
  fields.maze_id = *maze_id;
  fields.target_cell = path_planner_.target_cell();
  fields.ball_seq = ball_seq;
  fields.status = route.status;
  fields.ball_cell = route.ball_cell;
  fields.target_points_mm = route.target_points_mm;
  fields.distance_to_exit_cells = route.distance_to_exit_cells;
  publish_(topics::kPlanRoute, message_fields(fields));
}

void VisionNode::publish_events(const std::vector<msg::VisionEvent>& events) {
  for (const msg::VisionEvent& event : events) {
    publish_(topics::kVisionEvent, message_fields(event));
  }
  overlay_renderer_.show_wall_hits(events);
}

// Gives the edit detector a rectified copy of this frame when one is due (edit_rate_hz).
void VisionNode::submit_edit_frame(const cv::Mat& frame, const BallState& ball) {
  const double now = now_s();
  if (!edit_monitor_.is_frame_due(now, variables_.get("edit_rate_hz").get<double>())) {
    return;
  }
  const std::optional<BoardPoint> ball_mm =
      ball.is_visible ? std::optional<BoardPoint>(BoardPoint{ball.x_mm, ball.y_mm}) : std::nullopt;
  cv::Mat rectified;
  int markers_found = 0;  // no pixel -> board mapping: the detector counts it as hidden markers
  try {
    rectified = calibrator_.rectify(frame, kEditFrameSizePx);
    markers_found = calibrator_.markers_found();
  } catch (const NotCalibratedError&) {
    rectified.release();
  }
  edit_monitor_.submit(rectified, markers_found, ball_mm, edit_settings_from(variables_), now);
  if (!options_.is_edit_monitor_threaded) {
    process_edit_monitor_in_loop();
  }
}

// vision/image at image_rate_hz (0 = off).
void VisionNode::publish_image_if_due(const cv::Mat& frame, const BallState& ball, bool is_on_exit) {
  const double rate_hz = variables_.get("image_rate_hz").get<double>();
  const double now = now_s();
  if (!options_.publish_image || rate_hz <= 0.0 || now < next_image_s_) {
    return;
  }
  // The next time follows the planned one, not this late one, so the mean rate is right although the images only come
  // with the frames. Only after a pause of a period or more the times start again from now.
  const double period_s = 1.0 / rate_hz;
  const bool is_on_schedule = now - next_image_s_ < period_s;
  next_image_s_ = (is_on_schedule ? next_image_s_ : now) + period_s;
  overlay_extras_.target_cell = target_cell_;
  overlay_extras_.is_on_exit = is_on_exit;
  options_.publish_image(overlay_renderer_.render(frame, ball, maze_, overlay_extras_));
}

void VisionNode::stop_at_the_end_of_the_clip() {
  if (options_.clip_dir && grabber_.is_clip_finished()) {
    log_info("end of the clip");
    loop_.stop();
  }
}

// ------------------------------------------------------------ maze scan

void VisionNode::start_manual_scan() {
  edit_monitor_.begin_manual_scan();
  maze_scan_path_.start();
}

void VisionNode::start_automatic_scan() { maze_scan_path_.start(); }

void VisionNode::cancel_scan() {
  maze_scan_path_.cancel();
  answer_scan_requests(msg::ReplyResult::kFailed, std::string(kReasonHandPresent));
}

// C.8: "Hand in the playfield -> ... routes stop until a new scan is valid." The maze stays for the events (exit, wall
// hits); the next valid scan builds the planner again, with the same maze_id when no wall moved.
void VisionNode::stop_routes() {
  path_planner_.invalidate();
  overlay_extras_.distance_steps.reset();
  overlay_extras_.route_points_mm.clear();
}

// Publishes the maze of a valid scan; after a failed one no route of the old maze is used (C-R8). The edit state flow
// gets the end of the scan either way.
void VisionNode::use_scan_outcome(const ScanOutcome& outcome) {
  maze_match_ = outcome.maze_match;
  maze_ = outcome.maze;
  is_exit_marker_found_ = outcome.is_exit_marker_found;
  if (outcome.target_cell != target_cell_) {
    log_info("the exit marker is the target again");  // a scan only drops a target, it never selects one
    target_cell_ = outcome.target_cell;
  }
  overlay_extras_.differing_walls = outcome.differing_walls;
  overlay_extras_.scan_failure_reason = outcome.reason;
  if (!outcome.maze || !outcome.source) {
    path_planner_.invalidate();
    overlay_extras_.distance_steps.reset();
    edit_monitor_.scan_failed(outcome.reason);
    const std::optional<std::string> reason =
        outcome.reason ? std::optional<std::string>(msg::to_string(*outcome.reason)) : std::nullopt;
    answer_scan_requests(msg::ReplyResult::kFailed, reason);
    return;
  }
  maze_source_ = *outcome.source;
  use_scanned_maze(*outcome.maze);
}

void VisionNode::use_scanned_maze(const MazeGrid& maze) {
  const std::optional<DistanceMap> steps = path_planner_.build(maze, target_cell_);
  overlay_extras_.distance_steps = steps;
  if (!steps) {
    // New guard: MazeScanPath only gives mazes that validate, and build() refuses only the ones that do not, so this
    // cannot happen; were it to, the maze is not published, as a failed scan.
    maze_.reset();
    edit_monitor_.scan_failed(msg::EditReason::kScanInvalid);
    answer_scan_requests(msg::ReplyResult::kFailed, std::string(msg::to_string(msg::EditReason::kScanInvalid)));
    return;
  }
  publish_maze(maze);
  publish_(topics::kPlanDistanceMap, distance_map_fields(maze, *steps, target_cell_));
  ball_tracker_.set_ball_diameter_mm(maze.ball_diameter_mm());
  edit_monitor_.set_maze(maze);
  edit_monitor_.scan_succeeded(maze.maze_id(), has_path(maze, *steps, last_visible_ball_cell(maze)));
  answer_scan_requests(msg::ReplyResult::kDone);
  log_info("maze " + maze.maze_id() + " published (source " + std::string(msg::to_string(maze_source_)) +
           ", maze_match " + maze_match_ + ")");
}

// Agreed with Arif (#300, 2026-12-23): no timer of its own; a scan running while the camera counts as lost (C.8) ends
// with failed, reason camera_lost.
// ASSUMPTION: the edit state flow gets it as a failed scan with markers_hidden: without a frame no marker is seen.
void VisionNode::fail_scan_of_a_lost_camera() {
  if (!maze_scan_path_.is_running()) {
    return;
  }
  maze_scan_path_.cancel();
  edit_monitor_.scan_failed(msg::EditReason::kMarkersHidden);
  answer_scan_requests(msg::ReplyResult::kFailed, std::string(kReasonCameraLost));
  log_warning("maze scan failed: the camera is lost");
}

// The cell of the new maze where the ball was last seen; empty before the ball has been seen.
std::optional<Cell> VisionNode::last_visible_ball_cell(const MazeGrid& maze) const {
  if (!last_visible_ball_) {
    return std::nullopt;
  }
  return maze.cell_of(BoardPoint{last_visible_ball_->x_mm, last_visible_ball_->y_mm});
}

// ------------------------------------------------------------ target selection

void VisionNode::set_target(const std::optional<std::string>& request_id, std::optional<Cell> cell) {
  if (const std::optional<std::string_view> rejection = target_rejection(cell)) {
    log_warning("set_target refused: " + std::string(*rejection));
    reply(request_id, msg::Command::kSetTarget, msg::ReplyResult::kRejected, std::string(*rejection));
    return;
  }
  reply(request_id, msg::Command::kSetTarget, msg::ReplyResult::kAccepted);
  // Agreed with Arif (#308): the cell of the exit marker is the exit marker itself, so that the route and is_on_exit
  // both use the marker. Without a marker exit_cell is the selected target, which null would lose.
  const bool is_marker_cell = is_exit_marker_found_ && cell == maze_->exit_cell();
  use_target(is_marker_cell ? std::nullopt : cell);
  reply(request_id, msg::Command::kSetTarget, msg::ReplyResult::kDone);
}

std::optional<std::string_view> VisionNode::target_rejection(std::optional<Cell> cell) const {
  if (!maze_) {
    return kReasonNoMaze;
  }
  if (!cell) {
    return is_exit_marker_found_ ? std::nullopt : std::optional<std::string_view>(kReasonNoExitMarker);
  }
  if (cell->row < 0 || cell->row >= maze_->rows() || cell->col < 0 || cell->col >= maze_->cols()) {
    return kReasonOutsideMaze;
  }
  if (cell == maze_->start_cell()) {
    return kReasonStartCell;
  }
  return std::nullopt;
}

// The current maze with a new target: the maze_id stays (IF-04).
void VisionNode::use_target(std::optional<Cell> cell) {
  target_cell_ = cell;
  if (cell && !is_exit_marker_found_) {
    maze_ = with_exit_at_target(*maze_, *cell);
  }
  publish_maze(*maze_);
  // ASSUMPTION (#308): while an edit is open the routes are stopped (C.8), and set_target must not start them again.
  // The next valid scan plans to the new target; until then plan/distance_map has another target_cell than vision/maze,
  // so nobody uses it.
  if (!path_planner_.maze_id()) {
    return;
  }
  const std::optional<DistanceMap> steps = path_planner_.build(*maze_, target_cell_);
  overlay_extras_.distance_steps = steps;
  if (!steps) {
    return;  // cannot happen: the maze is valid and target_rejection() checked the cell
  }
  publish_(topics::kPlanDistanceMap, distance_map_fields(*maze_, *steps, target_cell_));
  edit_monitor_.target_changed(has_path(*maze_, *steps, last_visible_ball_cell(*maze_)));
}

void VisionNode::publish_maze(const MazeGrid& maze) {
  publish_(topics::kVisionMaze, maze_fields(maze, maze_source_, target_cell_));
}

// ------------------------------------------------------------ bus

void VisionNode::publish_variables_spec() {
  publish_(topics::variables_spec(kConfigKey), message_fields(variables_.to_spec()));
}

// vision/edit_state: the fields of the state flow and the game_id of the current game (IF-04).
void VisionNode::publish_edit_state(const msg::VisionEditState& fields) {
  msg::VisionEditState message = fields;
  message.game_id = game_state_ ? game_state_->message.game_id : std::nullopt;
  publish_(topics::kVisionEditState, message_fields(message));
}

void VisionNode::reply(const std::optional<std::string>& request_id, std::optional<msg::Command> cmd,
                       msg::ReplyResult result, std::optional<std::string> reason) {
  if (!request_id) {
    return;  // IF-07: a command without a request_id gets no reply
  }
  msg::SysReply message;
  message.request_id = *request_id;
  message.cmd = cmd;
  message.result = result;
  message.reason = std::move(reason);
  publish_(topics::sys_reply(kProgramId), message_fields(message));
}

void VisionNode::answer_scan_requests(msg::ReplyResult result, std::optional<std::string> reason) {
  const std::vector<std::string> request_ids = std::exchange(scan_request_ids_, {});
  for (const std::string& request_id : request_ids) {
    reply(request_id, msg::Command::kReadMaze, result, reason);
  }
}

void VisionNode::run_in_loop(std::function<void()> task) {
  if (options_.is_edit_monitor_threaded) {
    loop_.post(std::move(task));
    return;
  }
  task();
}

void VisionNode::process_edit_monitor_in_loop() { edit_monitor_.process_pending(); }

// ------------------------------------------------------------ free functions

bool has_path(const MazeGrid& maze, const DistanceMap& steps, std::optional<Cell> ball_cell) {
  const std::optional<Cell> cell = ball_cell ? ball_cell : maze.start_cell();
  if (cell) {
    return steps.at(static_cast<std::size_t>(cell->row)).at(static_cast<std::size_t>(cell->col)) !=
           kUnreachableSteps;
  }
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      // The target itself is the only cell with 0 steps.
      if (steps.at(static_cast<std::size_t>(row)).at(static_cast<std::size_t>(col)) > 0) {
        return true;
      }
    }
  }
  return false;
}

}  // namespace ondos::vision
