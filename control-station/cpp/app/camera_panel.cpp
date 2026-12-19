#include "app/camera_panel.h"

#include <imgui.h>

#include <string>

#include "ondos/generated/topics.h"

namespace ondos::control_station {

CameraPanel::CameraPanel(Bus& bus) : bus_(bus) {}

CameraPanel::~CameraPanel() { on_close(); }

void CameraPanel::on_image(const std::vector<std::uint8_t>& jpeg) {
  ++image_count_;
  last_image_bytes_ = jpeg.size();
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

void CameraPanel::draw() const {
  if (image_count_ == 0) {
    ImGui::TextUnformatted("No camera image yet");
    return;
  }
  const std::string text = "Images received: " + std::to_string(image_count_) + ", last one " +
                           std::to_string(last_image_bytes_) + " bytes";
  ImGui::TextUnformatted(text.c_str());
}

bool CameraPanel::is_subscribed() const { return image_subscription_.has_value(); }

std::size_t CameraPanel::image_count() const { return image_count_; }

}  // namespace ondos::control_station
