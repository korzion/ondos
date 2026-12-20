// CameraPanel (E.5, PORTING.md section 9): closed by default, subscribed to vision/image only while open. The skeleton
// (#327) has the subscription only; showing the image and the E-T9 camera log are #332.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ondos/bus.h"

namespace ondos::control_station {

class CameraPanel {
 public:
  explicit CameraPanel(Bus& bus);
  ~CameraPanel();
  CameraPanel(const CameraPanel&) = delete;
  CameraPanel& operator=(const CameraPanel&) = delete;
  CameraPanel(CameraPanel&&) = delete;
  CameraPanel& operator=(CameraPanel&&) = delete;

  // ---- E.5 method
  void on_image(const std::vector<std::uint8_t>& jpeg);

  // The panel's window opened or closed (View menu, the window's close button, Reset layout). Not in the E.5
  // table (rule 9, noted on #327).
  void on_open();
  void on_close();
  void draw() const;

  [[nodiscard]] bool is_subscribed() const;
  [[nodiscard]] std::size_t image_count() const;

 private:
  Bus& bus_;
  std::optional<SubscriptionId> image_subscription_;
  std::size_t image_count_ = 0;
  std::size_t last_image_bytes_ = 0;
};

}  // namespace ondos::control_station
