// EditMonitor of C · Vision (#50): runs EditDetector and EditStateFlow in their own thread and gives vision/edit_state
// its fields.
//
// C.5: the detector works on a 160 x 120 rectified copy at edit_rate_hz in its own thread, so that ball tracking keeps
// its frame rate. The frame loop of VisionNode hands over a copy when one is due (is_frame_due, submit); this thread
// checks it, lets EditStateFlow decide, and publishes through the function it was given. The frame loop is told what
// to do with the maze scan and the routes through three more functions (request_scan, cancel_scan, stop_routes).
//
// PORTING.md section 13: one event loop per process, and EditMonitor stays a helper thread. The functions are called
// from this thread (publish also from the caller of begin_manual_scan / scan_succeeded / scan_failed), so VisionNode
// hands their work to its event loop with EventLoop::post(): the scan, the path planner and the bus stay in the loop.
//
// ASSUMPTIONS (#50), as in vision/edit_monitor.py:
// - The rectified copy is made in the frame loop (one warp of 160 x 120 pixels at edit_rate_hz) and the detector and
//   the flow run in this thread: BoardCalibrator is not shared with it.
// - The detector keeps the walls and the exit of the last VALID maze as its mask (set_maze); a failed scan does not
//   remove it, so the exit marker is not taken for a hand.
// - Without frames (camera lost) the state is still repeated every second (IF-04: change + 1 Hz).
// - The variables of the detector come with each frame as EditSettings (#305), so they are not shared between threads.
#pragma once

#include <condition_variable>
#include <functional>
#include <mutex>
#include <opencv2/core.hpp>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/edit_detector.h"
#include "ondos/vision/edit_state_flow.h"

namespace ondos::vision {

constexpr int kEditFrameWidthPx = 160;  // the rectified copy (C.5)
constexpr int kEditFrameHeightPx = 120;
constexpr double kWakePeriodS = kEditStateRepeatS / 2;  // the thread looks at least this often: the 1 Hz repeat

// What EditMonitor tells VisionNode. Called from the EditMonitor thread; VisionNode posts the work to its loop.
// publish is called with the monitor's lock held and must not call EditMonitor.
struct EditMonitorActions {
  std::function<void(const msg::VisionEditState&)> publish;  // state, maze_id and reason (game_id is VisionNode's)
  std::function<void()> request_scan;                         // an automatic rescan starts
  std::function<void()> cancel_scan;                          // a running automatic scan is cancelled
  std::function<void()> stop_routes;                          // an edit started: no plan/route until a valid scan
};

// The edit detection of VisionNode: one thread, the detector and the state flow behind one lock.
class EditMonitor {
 public:
  // marker_corners_mm: the marker squares EditDetector ignores (BoardCalibrator::marker_corners_mm()).
  // clock is called from the monitor thread and from the callers of begin_manual_scan / scan_succeeded / scan_failed:
  // it must be safe to call from both (now_s() is; a clock that reads the frame time needs an atomic).
  EditMonitor(const EditSettings& settings, cv::Size2d plate_size_mm, EditMonitorActions actions,
              EditDetector::Clock clock, std::vector<MarkerCornersMm> marker_corners_mm = {});
  ~EditMonitor();
  EditMonitor(const EditMonitor&) = delete;
  EditMonitor& operator=(const EditMonitor&) = delete;

  // ---- the frame loop
  // True when a new copy is due: the detector runs at edit_rate_hz.
  [[nodiscard]] bool is_frame_due(double now_s, double edit_rate_hz) const;
  // Hands over the rectified image of this frame (empty without a pixel -> board mapping: markers_found = 0) with the
  // variables of the detector as they are now (edit_settings_from). The pixels are copied: the caller may reuse or
  // draw on its image afterwards.
  void submit(const cv::Mat& rectified, int markers_found, std::optional<BoardPoint> ball_mm,
              const EditSettings& settings, double now_s);
  // The maze of the last valid scan.
  void set_maze(const MazeGrid& maze);
  // read_maze: the flow shows rescanning; the caller starts the scan.
  void begin_manual_scan();
  // The end of the scan that is running: a valid maze (has_path: the planner found a way to the exit) or a failure.
  void scan_succeeded(const std::string& maze_id, bool has_path);
  void scan_failed(std::optional<msg::EditReason> reason);
  // Another target was selected on the current maze.
  void target_changed(bool has_path);

  // ---- the thread
  // Publishes the first state (retained, so a late reader has one) and starts the thread. Throws std::logic_error
  // when the thread is already running.
  void start();
  // Ends the thread after its current round; also done by the destructor.
  void stop();
  // One round of the thread: uses the newest copy if there is one, publishes if it is due. Public for the tests.
  void process_pending();

 private:
  struct Pending {
    cv::Mat frame;
    int markers_found = 0;
    std::optional<BoardPoint> ball_mm;
    EditSettings settings;
  };

  void run();
  void publish_if_due(const EditStateStep& step);  // with mutex_ held

  EditMonitorActions actions_;
  EditDetector detector_;
  EditStateFlow flow_;
  std::mutex mutex_;  // detector_, flow_, pending_, wake_ and stop_request_
  std::condition_variable wake_signal_;
  std::optional<Pending> pending_;
  bool wake_ = false;
  bool stop_request_ = false;
  std::optional<double> last_submit_s_;  // used by the frame loop only
  std::thread thread_;
};

}  // namespace ondos::vision
