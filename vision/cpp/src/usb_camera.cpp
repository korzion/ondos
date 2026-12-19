#include "ondos/vision/usb_camera.h"

namespace ondos::vision {
namespace {

#ifdef _WIN32
// DirectShow on Windows: the default backend there opens slowly and ignores manual exposure.
constexpr int kCameraBackend = cv::CAP_DSHOW;
// CAP_PROP_AUTO_EXPOSURE value that switches the camera to manual exposure; each backend uses its own value.
constexpr double kManualExposureMode = 0.25;
#else
constexpr int kCameraBackend = cv::CAP_V4L2;
constexpr double kManualExposureMode = 1.0;
#endif

}  // namespace

UsbCamera::UsbCamera(int camera_index, const CameraSettings& settings) {
  if (!capture_.open(camera_index, kCameraBackend)) {
    return;
  }
  capture_.set(cv::CAP_PROP_FRAME_WIDTH, settings.frame_width_px);
  capture_.set(cv::CAP_PROP_FRAME_HEIGHT, settings.frame_height_px);
  capture_.set(cv::CAP_PROP_FPS, settings.camera_fps_hz);
}

bool UsbCamera::is_open() const { return capture_.isOpened(); }

bool UsbCamera::grab() { return capture_.grab(); }

bool UsbCamera::retrieve(cv::Mat& frame) { return capture_.retrieve(frame); }

void UsbCamera::set_exposure(double exposure, double gain) {
  capture_.set(cv::CAP_PROP_AUTO_EXPOSURE, kManualExposureMode);
  capture_.set(cv::CAP_PROP_EXPOSURE, exposure);
  capture_.set(cv::CAP_PROP_GAIN, gain);
}

std::unique_ptr<Camera> open_usb_camera(int camera_index, const CameraSettings& settings) {
  auto camera = std::make_unique<UsbCamera>(camera_index, settings);
  if (!camera->is_open()) {
    return nullptr;
  }
  return camera;
}

}  // namespace ondos::vision
