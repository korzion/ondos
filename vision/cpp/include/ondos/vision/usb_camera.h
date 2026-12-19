// UsbCamera: the USB camera through OpenCV (C.5, FrameGrabber's camera source), as vision/frame_grabber.py opens it.
#pragma once

#include <memory>
#include <opencv2/core.hpp>
#include <opencv2/videoio.hpp>

#include "ondos/vision/camera.h"

namespace ondos::vision {

class UsbCamera final : public Camera {
 public:
  // Opens the camera with the backend of the platform and asks for the frame size and rate; is_open() tells whether
  // it worked.
  UsbCamera(int camera_index, const CameraSettings& settings);

  [[nodiscard]] bool is_open() const;

  bool grab() override;
  bool retrieve(cv::Mat& frame) override;
  void set_exposure(double exposure, double gain) override;

 private:
  cv::VideoCapture capture_;
};

// The CameraOpener of the real program: a UsbCamera, or null when it cannot be opened.
std::unique_ptr<Camera> open_usb_camera(int camera_index, const CameraSettings& settings);

}  // namespace ondos::vision
