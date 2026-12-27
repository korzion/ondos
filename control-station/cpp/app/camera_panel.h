// CameraPanel (E.5, PORTING.md section 9; was CameraTab, control-station/src/renderer/cameraTab.ts): shows the camera
// image of vision/image. Closed by default, subscribed to vision/image only while open, so a closed panel costs the
// laptop nothing. The last image stays when the panel is closed (IF-04: "Image panel shows the last frame").
#pragma once

#include <imgui.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "app/test_log.h"
#include "ondos/bus.h"

namespace ondos::control_station {

// E-T9 image log (control-station/src/common/cameraLog.ts): on when ONDOS_CAMERA_LOG names a file. One line per camera
// image the panel takes, {t_s, bytes}: wall-clock time and the size of the JPEG.
inline constexpr char kCameraLogEnvironment[] = "ONDOS_CAMERA_LOG";

// Where the decoded image goes to be drawn: an OpenGL texture in the cs_app program (gl_camera_texture.h). The tests
// have none, so they never need a window.
class CameraTexture {
 public:
  CameraTexture() = default;
  virtual ~CameraTexture() = default;
  CameraTexture(const CameraTexture&) = delete;
  CameraTexture& operator=(const CameraTexture&) = delete;
  CameraTexture(CameraTexture&&) = delete;
  CameraTexture& operator=(CameraTexture&&) = delete;

  // Replaces the picture with width x height pixels of 4 bytes (R, G, B, A), row by row from the top.
  virtual void upload(const std::uint8_t* rgba, int width, int height) = 0;
  [[nodiscard]] virtual ImTextureID id() const = 0;
};

class CameraPanel {
 public:
  explicit CameraPanel(Bus& bus, TestLog camera_log = TestLog(), std::unique_ptr<CameraTexture> texture = nullptr);
  ~CameraPanel();
  CameraPanel(const CameraPanel&) = delete;
  CameraPanel& operator=(const CameraPanel&) = delete;
  CameraPanel(CameraPanel&&) = delete;
  CameraPanel& operator=(CameraPanel&&) = delete;

  // ---- E.5 method. IF-04: the payload of vision/image is raw JPEG bytes, without the JSON envelope.
  void on_image(const std::vector<std::uint8_t>& jpeg);

  // The panel's window opened or closed (View menu, the window's close button, Reset layout). Not in the E.5
  // table (rule 9, noted on #327).
  void on_open();
  void on_close();
  // Decodes the newest image if it is new and draws it, as wide as the panel at most.
  void draw();

  [[nodiscard]] bool is_subscribed() const;
  [[nodiscard]] std::size_t image_count() const;
  // Size of the last image that could be decoded; empty before the first one.
  [[nodiscard]] std::optional<ImVec2> image_size() const { return image_size_; }
  // The newest image could not be decoded; the one before it stays on the screen.
  [[nodiscard]] bool is_last_image_broken() const { return is_last_image_broken_; }

 private:
  void decode_newest_image();

  Bus& bus_;
  TestLog camera_log_;
  std::unique_ptr<CameraTexture> texture_;
  std::optional<SubscriptionId> image_subscription_;
  std::size_t image_count_ = 0;
  // Only the newest image is decoded, once, when the panel is drawn: up to 10 images a second come (E-R6), and an
  // image that is replaced before the next frame is never shown.
  std::vector<std::uint8_t> newest_jpeg_;
  bool is_newest_decoded_ = true;
  bool is_last_image_broken_ = false;
  std::optional<ImVec2> image_size_;
};

}  // namespace ondos::control_station
