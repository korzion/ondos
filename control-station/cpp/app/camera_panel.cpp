#include "app/camera_panel.h"

#include <imgui.h>

#include <algorithm>
#include <chrono>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <string>
#include <utility>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr char kNoImageText[] = "No camera image yet";
constexpr char kBrokenImageText[] = "The last camera image could not be read";

double wall_now_s() {
  return std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
}

}  // namespace

CameraPanel::CameraPanel(Bus& bus, TestLog camera_log, std::unique_ptr<CameraTexture> texture)
    : bus_(bus), camera_log_(std::move(camera_log)), texture_(std::move(texture)) {}

CameraPanel::~CameraPanel() { on_close(); }

void CameraPanel::on_image(const std::vector<std::uint8_t>& jpeg) {
  ++image_count_;
  newest_jpeg_ = jpeg;
  is_newest_decoded_ = false;
  // E-T9: the line is written when the panel takes the new image, as the TypeScript tab wrote it when it set img.src.
  camera_log_.write_line(Json{{"t_s", wall_now_s()}, {"bytes", jpeg.size()}});
}

void CameraPanel::on_open() {
  if (image_subscription_) {
    return;
  }
  image_subscription_ = bus_.subscribe(
      std::string(topics::kVisionImage), [this](const ReceivedMessage& received) { on_image(received.jpeg); },
      ReplayMessages::Accept);
}

void CameraPanel::on_close() {
  if (!image_subscription_) {
    return;
  }
  bus_.unsubscribe(*image_subscription_);
  image_subscription_.reset();
}

void CameraPanel::decode_newest_image() {
  if (is_newest_decoded_) {
    return;
  }
  is_newest_decoded_ = true;
  // ASSUMPTION (#332): OpenCV, already in vcpkg.json for Vision, decodes the JPEG; the browser did it before.
  cv::Mat bgr;
  if (!newest_jpeg_.empty()) {
    const cv::Mat encoded(1, static_cast<int>(newest_jpeg_.size()), CV_8UC1, newest_jpeg_.data());
    try {
      bgr = cv::imdecode(encoded, cv::IMREAD_COLOR);
    } catch (const cv::Exception&) {
      // OpenCV throws for some headers it will not read (e.g. over 2^30 pixels, its image size limit); such an image
      // is broken like any other the browser could not show.
      bgr.release();
    }
  }
  if (bgr.empty()) {
    is_last_image_broken_ = true;
    return;
  }
  is_last_image_broken_ = false;
  cv::Mat rgba;
  cv::cvtColor(bgr, rgba, cv::COLOR_BGR2RGBA);
  image_size_ = ImVec2{static_cast<float>(rgba.cols), static_cast<float>(rgba.rows)};
  if (texture_) {
    texture_->upload(rgba.ptr<std::uint8_t>(), rgba.cols, rgba.rows);
  }
}

void CameraPanel::draw() {
  decode_newest_image();
  if (image_count_ == 0) {
    ImGui::TextUnformatted(kNoImageText);
    return;
  }
  if (is_last_image_broken_) {
    ImGui::TextUnformatted(kBrokenImageText);
  }
  if (!image_size_) {
    return;
  }
  // The 640 px image shrinks with a narrow panel and is never drawn larger than it is.
  const float scale = std::min(1.0F, ImGui::GetContentRegionAvail().x / image_size_->x);
  const ImVec2 size{image_size_->x * scale, image_size_->y * scale};
  if (texture_) {
    ImGui::Image(texture_->id(), size);
  } else {
    ImGui::Dummy(size);  // no texture (the tests): the place the image takes
  }
}

bool CameraPanel::is_subscribed() const { return image_subscription_.has_value(); }

std::size_t CameraPanel::image_count() const { return image_count_; }

}  // namespace ondos::control_station
