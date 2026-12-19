// The camera as FrameGrabber's helper thread reads it: the USB camera (usb_camera.h), or a stand-in in the tests.
#pragma once

#include <functional>
#include <memory>
#include <opencv2/core.hpp>

namespace ondos::vision {

// Frame size and rate asked of the camera (vision_config.json: frame_width_px, frame_height_px, camera_fps_hz).
struct CameraSettings {
  int frame_width_px = 0;
  int frame_height_px = 0;
  double camera_fps_hz = 0.0;
};

// Used from one thread at a time: FrameGrabber's helper thread once the camera is open.
class Camera {
 public:
  virtual ~Camera() = default;

  // Waits for the next frame; false when none came. The frame's arrival time is taken right after it.
  virtual bool grab() = 0;
  // Decodes the grabbed frame; false when it cannot be decoded.
  virtual bool retrieve(cv::Mat& frame) = 0;
  // Manual exposure and gain, raw OpenCV values (they depend on the camera backend).
  virtual void set_exposure(double exposure, double gain) = 0;
};

// Opens a camera by its index; null when it cannot be opened.
using CameraOpener = std::function<std::unique_ptr<Camera>(int camera_index, const CameraSettings& settings)>;

}  // namespace ondos::vision
