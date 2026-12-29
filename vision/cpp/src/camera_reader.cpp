#include "ondos/vision/camera_reader.h"

#include <chrono>
#include <utility>

#include "ondos/clock.h"

namespace ondos::vision {
namespace {

// Short pause when no frame came, so a missing camera does not use a full CPU core (NO_FRAME_WAIT_S in
// vision/vision_node.py).
constexpr auto kNoFrameWait = std::chrono::milliseconds(10);

}  // namespace

CameraReader::CameraReader(OpenCamera open_camera, OpenedCallback on_opened, FrameCallback on_frame)
    : open_camera_(std::move(open_camera)),
      on_opened_(std::move(on_opened)),
      on_frame_(std::move(on_frame)),
      thread_([this] { run(); }) {}

CameraReader::~CameraReader() {
  is_stop_requested_ = true;
  thread_.join();
}

void CameraReader::set_exposure(double exposure, double gain) {
  const std::lock_guard<std::mutex> lock(exposure_mutex_);
  requested_exposure_ = Exposure{exposure, gain};
}

void CameraReader::run() {
  camera_ = open_camera_();
  on_opened_(camera_ != nullptr);
  if (!camera_) {
    return;
  }
  while (!is_stop_requested_) {
    apply_requested_exposure();
    if (!camera_->grab()) {
      std::this_thread::sleep_for(kNoFrameWait);
      continue;
    }
    const double t_arrival_s = now_s();
    cv::Mat frame;  // a new buffer every time: the loop may still hold the previous frame
    if (camera_->retrieve(frame)) {
      on_frame_(std::move(frame), t_arrival_s);
    }
  }
}

void CameraReader::apply_requested_exposure() {
  std::optional<Exposure> exposure;
  {
    const std::lock_guard<std::mutex> lock(exposure_mutex_);
    exposure.swap(requested_exposure_);
  }
  if (exposure) {
    camera_->set_exposure(exposure->exposure, exposure->gain);
  }
}

}  // namespace ondos::vision
