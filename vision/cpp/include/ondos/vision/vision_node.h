// VisionNode of C · Vision (design document C.5): the main part of the Vision program, as vision/vision_node.py.
//
// It runs the per-frame parts in the order of C.5 for every frame FrameGrabber gives (calibration, the maze scan,
// ball state, events, edit state, then the route for that ball sample), applies the game-state rules to the Vision
// commands, answers them on sys/reply/vision (IF-07) and publishes the vision/* and plan/* topics (IF-04).
//
// PORTING.md section 4: everything runs in the program's one EventLoop. Frames come from FrameGrabber in the loop,
// bus messages from the Bus in the loop (subscribe_inputs), and the missing-frame check and vision/status run on loop
// timers. Only EditMonitor has its own thread (C.5); VisionNode posts what it asks for to the loop.
//
// Different from C.5 ("run(), on_command(msg), on_variables(msg)"): there is no run(), because main() runs the loop
// (start(), loop.run(), stop()); the bus handlers take the typed messages of the shared Bus.
#pragma once

#include <cstdint>
#include <filesystem>
#include <functional>
#include <opencv2/core.hpp>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/message.h"
#include "ondos/planning.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/ball_tracker.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/camera.h"
#include "ondos/vision/camera_search.h"
#include "ondos/vision/cpu_meter.h"
#include "ondos/vision/edit_monitor.h"
#include "ondos/vision/event_detector.h"
#include "ondos/vision/frame_grabber.h"
#include "ondos/vision/frame_stats.h"
#include "ondos/vision/maze_scan_path.h"
#include "ondos/vision/overlay_renderer.h"
#include "ondos/vision/path_planner.h"
#include "ondos/vision/usb_camera.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

inline constexpr std::string_view kProgramId = "vision";  // envelope writer and sys/online/vision (IF-03)
constexpr double kStatusPeriodS = 1.0;                    // vision/status at 1 Hz (IF-04)
constexpr double kCameraLostTimeoutS = 1.0;               // no frame for 1 s: the camera is lost (C.8)
// ASSUMPTION (#117): a start-up calibration that fails is tried again on a frame at least this long after the last
// try, so that a failing one neither blocks the loop nor fills the log. STARTING VALUE.
constexpr double kStartUpCalibrationRetryS = 1.0;
// ASSUMPTION (#47): C.8 keeps publishing vision/ball while the camera is lost, but gives no rate. The lowest camera
// frame rate is used (C.4: 30 fps); the timer has whole milliseconds, so it is 33 ms. STARTING VALUE.
constexpr double kLostCameraBallPeriodS = 1.0 / 30.0;
// ASSUMPTION (#47): frame_age_ms has no meaning without a frame, but the field cannot be null. 0 is sent.
constexpr double kNoFrameAgeMs = 0.0;

// sys/reply/vision reasons (IF-07, agreed with Arif in #300 on 2026-12-23).
inline constexpr std::string_view kReasonWrongState = "wrong_state";    // not allowed in this game state
inline constexpr std::string_view kReasonNoFrame = "no_frame";          // no camera frame yet
inline constexpr std::string_view kReasonHandPresent = "hand_present";  // a hand cancelled the scan (5.5)
inline constexpr std::string_view kReasonCameraLost = "camera_lost";    // the camera was lost during the scan (C.8)
// Reasons of a rejected set_target (#375), besides wrong_state.
inline constexpr std::string_view kReasonNoMaze = "no_maze";                // no validated maze
inline constexpr std::string_view kReasonOutsideMaze = "outside_maze";      // the cell is not in the maze
inline constexpr std::string_view kReasonStartCell = "start_cell";          // the start cell cannot be the target
inline constexpr std::string_view kReasonNoExitMarker = "no_exit_marker";  // null, but the scan found no exit marker

struct VisionNodeOptions {
  // Set at start (C.7, IF-03): a different camera means a restart of Vision, never a live change. Only a camera that
  // was lost is searched on other indexes too (CameraSearch).
  int camera_index = 0;
  std::optional<std::filesystem::path> clip_dir;    // play this recorded clip instead of the camera
  std::optional<std::filesystem::path> record_dir;  // record every frame and its arrival time here
  std::filesystem::path maze_files_dir;             // the maze files a scan is matched with (shared/mazes/)
  // Vision's own values (bus fix 3): saved after every accepted cs/variables/vision; empty = not saved.
  std::optional<std::filesystem::path> variables_file;
  // Publishes vision/image (Bus::publish_jpeg: raw JPEG, no envelope); empty = no overlay is drawn (tests of other
  // parts).
  std::function<void(std::vector<std::uint8_t> jpeg)> publish_image;
  CameraOpener open_camera = open_usb_camera;
  // False: EditMonitor runs in the loop instead of its own thread, so a test on the fakes' virtual clock gets its
  // edit states at fixed points (shared/cpp fakes.h: threads do not follow the virtual clock).
  bool is_edit_monitor_threaded = true;
  // False: a camera is opened in the loop instead of in its helper thread, for the same reason.
  bool is_camera_opening_threaded = true;
};

class VisionNode {
 public:
  // Publishes the topic's own fields (Bus::publish) and returns the message as built, for its seq.
  using Publish = std::function<Json(std::string_view topic, const Json& fields)>;

  // variables must outlive the node: the parts read them at every frame.
  VisionNode(EventLoop& loop, const VisionConfig& config, VisionVariables& variables, Publish publish,
             VisionNodeOptions options);
  ~VisionNode();
  VisionNode(const VisionNode&) = delete;
  VisionNode& operator=(const VisionNode&) = delete;
  VisionNode(VisionNode&&) = delete;
  VisionNode& operator=(VisionNode&&) = delete;

  // Opens the frame source, publishes the variables spec and the first edit state and starts the timers. Throws
  // std::runtime_error when the clip cannot be opened, ClipExistsError when the record folder holds a clip. At the
  // end of a clip the node stops the loop.
  void start();
  // Stops the timers, EditMonitor and the frame source. Also done by the destructor.
  void stop();

  // ---- inputs (in the loop thread)
  // One frame of the source, with its laptop arrival time. FrameGrabber calls it; the tests call it with their frames.
  void on_frame(const cv::Mat& frame, double t_arrival_s);
  // cs/command: read_maze, calibrate_camera and set_target, answered on sys/reply/vision.
  void on_command(const Delivered<msg::CsCommand>& command);
  // cs/variables/vision: checked and applied, answered on sys/reply/vision; the spec is published again.
  void on_variables(const Json& message);
  void on_game_state(const Delivered<msg::GameState>& game_state);

 private:
  // ---- frame source and timers
  void open_camera_if_due();
  void on_camera_opened(int camera_index, bool is_open);
  // False for a frame of a camera that may not be ours: after a loss, until all markers are seen (#444).
  bool is_frame_of_our_camera(const cv::Mat& frame);
  void apply_exposure();
  [[nodiscard]] bool is_camera_ok(double now_s) const;
  void check_missing_frames();  // timer: a lost camera (C.8)
  void publish_status();        // timer: vision/status (IF-04)

  // ---- per frame
  void calibrate_at_start_up(const cv::Mat& frame);
  // Runs calibrate() on the frame; the calibrator's text when it fails.
  std::optional<std::string> calibrate(const cv::Mat& frame, std::string_view name);
  void feed_maze_scan(const cv::Mat& frame);
  [[nodiscard]] EventDetection detect_events(const BallState& ball);
  void publish_ball_sample(const BallState& ball, double age_ms, bool is_on_exit);
  void publish_route(const BallState& ball, std::int64_t ball_seq);
  void publish_events(const std::vector<msg::VisionEvent>& events);
  void submit_edit_frame(const cv::Mat& frame, const BallState& ball);
  void publish_image_if_due(const cv::Mat& frame, const BallState& ball, bool is_on_exit);
  void stop_at_the_end_of_the_clip();

  // ---- maze scan
  void start_manual_scan();
  void start_automatic_scan();
  void cancel_scan();  // a hand came back during the automatic scan (5.5)
  void stop_routes();  // an edit started (C.8)
  void use_scan_outcome(const ScanOutcome& outcome);
  void use_scanned_maze(const MazeGrid& maze);
  void fail_scan_of_a_lost_camera();
  [[nodiscard]] std::optional<Cell> last_visible_ball_cell(const MazeGrid& maze) const;

  // ---- target selection (IF-04, #375)
  void set_target(const std::optional<std::string>& request_id, std::optional<Cell> cell);
  // Why the cell (empty = the exit marker) cannot be the target now; empty when it can.
  [[nodiscard]] std::optional<std::string_view> target_rejection(std::optional<Cell> cell) const;
  void use_target(std::optional<Cell> cell);
  void publish_maze(const MazeGrid& maze);

  // ---- bus
  void publish_variables_spec();
  void publish_edit_state(const msg::VisionEditState& fields);
  void reply(const std::optional<std::string>& request_id, std::optional<msg::Command> cmd, msg::ReplyResult result,
             std::optional<std::string> reason = std::nullopt);
  // Answers every read_maze of the scan that ended (IF-07: a second read_maze restarts the scan, and both are
  // answered at its end).
  void answer_scan_requests(msg::ReplyResult result, std::optional<std::string> reason = std::nullopt);
  // EditMonitor's work, in the loop (posted from its thread, or run at once without the thread).
  void run_in_loop(std::function<void()> task);
  void process_edit_monitor_in_loop();

  EventLoop& loop_;
  VisionConfig config_;
  VisionVariables& variables_;
  Publish publish_;
  VisionNodeOptions options_;

  BoardCalibrator calibrator_;
  BallTracker ball_tracker_;
  EventDetector event_detector_;
  PathPlanner path_planner_;
  MazeScanPath maze_scan_path_;
  EditMonitor edit_monitor_;
  OverlayRenderer overlay_renderer_;
  CameraSearch camera_search_;
  FrameGrabber grabber_;
  FrameStats frame_stats_;
  CpuMeter cpu_meter_;

  std::optional<MazeGrid> maze_;  // the maze of the last valid scan; EventDetector needs it
  msg::MazeSource maze_source_ = msg::MazeSource::kScan;
  bool is_exit_marker_found_ = false;  // in the scan of maze_; without it the exit fields of maze_ give the target
  std::optional<Cell> target_cell_;    // the selected target; empty = the exit marker. Kept on a new maze_id
  std::string maze_match_ = std::string(kNoMazeMatch);
  std::vector<std::string> scan_request_ids_;  // read_maze requests answered at the end of the running scan
  std::optional<Delivered<msg::GameState>> game_state_;
  bool has_seen_markers_ = false;
  bool is_calibrated_once_ = false;  // calibrate() ran, at start-up or by the command
  double next_start_up_calibration_s_ = 0.0;
  std::optional<BallState> last_ball_;
  std::optional<BallState> last_visible_ball_;  // where the ball was last seen, for no_path (#50)
  cv::Mat last_frame_;
  std::optional<double> last_frame_s_;
  double next_image_s_ = 0.0;
  OverlayExtras overlay_extras_;  // what the overlay shows besides the frame, the ball and the maze
  std::vector<EventLoop::TimerId> timers_;
};

// The node's bus inputs: cs/command, cs/variables/vision and game/state (used by main() and the tests).
void subscribe_inputs(Bus& bus, VisionNode& node);

// False when the maze has no path to the target of the distance map (edit_state reason no_path, C-R8 "closing the exit
// gives no_path").
// ASSUMPTION (#50): the design gives no rule for "a valid maze without a path". It is read, in this order, from the cell
// where the ball was last seen (as plan/route does), from the start cell, and, when there is neither (a scanned maze
// has no start cell, IF-04), as "no cell other than the target reaches the target".
[[nodiscard]] bool has_path(const MazeGrid& maze, const DistanceMap& steps, std::optional<Cell> ball_cell);

}  // namespace ondos::vision
