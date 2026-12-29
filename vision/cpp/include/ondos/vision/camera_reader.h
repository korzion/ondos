// CameraReader: opens and reads a camera in a helper thread (PORTING.md section 4), so neither the opening (about 5 s
// with DirectShow) nor waiting for frames blocks the event loop. FrameGrabber hands its frames to the loop.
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

  // Opens the camera; null when it cannot be opened. Runs in the helper thread.
  using OpenCamera = std::function<std::unique_ptr<Camera>()>;
  // Runs in the helper thread once open_camera has ended, before the first frame.
  using OpenedCallback = std::function<void(bool is_open)>;

  // Starts the helper thread, which opens the camera and owns it. Without a camera the thread ends.
  CameraReader(OpenCamera open_camera, OpenedCallback on_opened, FrameCallback on_frame);
  // Stops the thread after its opening or its current grab and closes the camera.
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

  OpenCamera open_camera_;
  OpenedCallback on_opened_;
  FrameCallback on_frame_;
  std::unique_ptr<Camera> camera_;  // of the helper thread
  std::atomic<bool> is_stop_requested_{false};
  std::mutex exposure_mutex_;
  std::optional<Exposure> requested_exposure_;
  std::thread thread_;  // last: it starts once everything above is set up
};

}  // namespace ondos::vision
