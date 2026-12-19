// CameraReader: reads a camera in a helper thread (PORTING.md section 4), so waiting for frames never blocks the
// event loop. FrameGrabber hands its frames to the loop.
#pragma once

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <opencv2/core.hpp>
#include <optional>
#include <thread>

#include "ondos/vision/camera.h"

namespace ondos::vision {

class CameraReader {
 public:
  // Runs in the helper thread with every decoded frame and its laptop arrival time (taken right after grab(),
  // before decoding, so it is the time the frame reached the laptop: frame_age_ms, IF-04).
  using FrameCallback = std::function<void(cv::Mat frame, double t_arrival_s)>;

  // Starts the helper thread, which owns the camera from now on.
  CameraReader(std::unique_ptr<Camera> camera, FrameCallback on_frame);
  // Stops the thread after its current grab and closes the camera.
  ~CameraReader();
  CameraReader(const CameraReader&) = delete;
  CameraReader& operator=(const CameraReader&) = delete;
  CameraReader(CameraReader&&) = delete;
  CameraReader& operator=(CameraReader&&) = delete;

  // Any thread. The helper thread applies it before its next grab, so the camera is used from one thread only.
  void set_exposure(double exposure, double gain);

 private:
  struct Exposure {
    double exposure = 0.0;
    double gain = 0.0;
  };

  void run();
  void apply_requested_exposure();

  std::unique_ptr<Camera> camera_;
  FrameCallback on_frame_;
  std::atomic<bool> is_stop_requested_{false};
  std::mutex exposure_mutex_;
  std::optional<Exposure> requested_exposure_;
  std::thread thread_;  // last: it starts once everything above is set up
};

}  // namespace ondos::vision
