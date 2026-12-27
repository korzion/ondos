#include "ondos/vision/edit_monitor.h"

#include <chrono>
#include <exception>
#include <iostream>
#include <stdexcept>
#include <utility>

namespace ondos::vision {

EditMonitor::EditMonitor(const EditSettings& settings, cv::Size2d plate_size_mm, EditMonitorActions actions,
                         EditDetector::Clock clock, std::vector<MarkerCornersMm> marker_corners_mm)
    : actions_(std::move(actions)),
      detector_(settings, plate_size_mm, clock, std::move(marker_corners_mm)),
      flow_(clock) {}

EditMonitor::~EditMonitor() { stop(); }

bool EditMonitor::is_frame_due(double now_s, double edit_rate_hz) const {
  return !last_submit_s_ || now_s - *last_submit_s_ >= 1.0 / edit_rate_hz;
}

void EditMonitor::submit(const cv::Mat& rectified, int markers_found, std::optional<BoardPoint> ball_mm,
                         const EditSettings& settings, double now_s) {
  last_submit_s_ = now_s;
  // Without markers the detector does not look at the frame; an empty copy stands in for it. clone(): the thread checks
  // the pixels later, and the caller may reuse its buffer or draw the overlay on it.
  cv::Mat frame =
      rectified.empty() ? cv::Mat::zeros(kEditFrameHeightPx, kEditFrameWidthPx, CV_8UC1) : rectified.clone();
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    pending_ = Pending{std::move(frame), markers_found, ball_mm, settings};
    wake_ = true;
  }
  wake_signal_.notify_one();
}

void EditMonitor::set_maze(const MazeGrid& maze) {
  const std::lock_guard<std::mutex> lock(mutex_);
  detector_.set_maze(maze);
}

void EditMonitor::begin_manual_scan() {
  const std::lock_guard<std::mutex> lock(mutex_);
  const EditStateStep step = flow_.begin_manual_scan();
  detector_.mark_scanned();
  publish_if_due(step);
}

void EditMonitor::scan_succeeded(const std::string& maze_id, bool has_path) {
  const std::lock_guard<std::mutex> lock(mutex_);
  publish_if_due(flow_.scan_succeeded(maze_id, has_path));
}

void EditMonitor::scan_failed(std::optional<msg::EditReason> reason) {
  const std::lock_guard<std::mutex> lock(mutex_);
  publish_if_due(flow_.scan_failed(reason));
}

void EditMonitor::target_changed(bool has_path) {
  const std::lock_guard<std::mutex> lock(mutex_);
  publish_if_due(flow_.target_changed(has_path));
}

void EditMonitor::start() {
  if (thread_.joinable()) {
    throw std::logic_error("EditMonitor::start: the thread is already running");
  }
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    publish_if_due(flow_.tick());
    stop_request_ = false;
  }
  thread_ = std::thread([this] { run(); });
}

void EditMonitor::stop() {
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    stop_request_ = true;
    wake_ = true;
  }
  wake_signal_.notify_one();
  if (thread_.joinable()) {
    thread_.join();
  }
}

void EditMonitor::process_pending() {
  EditStateStep step;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    std::optional<Pending> pending = std::exchange(pending_, std::nullopt);
    if (!pending) {
      step = flow_.tick();
    } else {
      detector_.set_settings(pending->settings);
      step = flow_.update(detector_.update(pending->frame, pending->markers_found, pending->ball_mm));
      if (step.start_scan) {
        detector_.mark_scanned();  // at the start of the scan, not at its end (review of #178)
      }
    }
    publish_if_due(step);
  }
  if (step.start_scan) {
    actions_.request_scan();
  }
  if (step.cancel_scan) {
    actions_.cancel_scan();
  }
  if (step.stop_routes) {
    actions_.stop_routes();
  }
}

void EditMonitor::run() {
  const auto wake_period = std::chrono::duration<double>(kWakePeriodS);
  while (true) {
    {
      std::unique_lock<std::mutex> lock(mutex_);
      wake_signal_.wait_for(lock, wake_period, [this] { return wake_; });
      wake_ = false;
      if (stop_request_) {
        return;
      }
    }
    try {
      process_pending();
    } catch (const std::exception& error) {
      // The thread must not end: a missing edit_state would pause the game for good.
      std::cerr << "edit-monitor: the edit check failed (" << error.what()
                << "); it is tried again with the next frame" << std::endl;
    }
  }
}

void EditMonitor::publish_if_due(const EditStateStep& step) {
  if (step.is_publish_due) {
    actions_.publish(flow_.fields());
  }
}

}  // namespace ondos::vision
