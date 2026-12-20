// The camera image as an OpenGL texture (cs_app program only; the library and its tests have no OpenGL). It needs the
// window's OpenGL context, so it is made after AppWindow and freed before it.
#pragma once

#include <cstdint>

#include "app/camera_panel.h"

namespace ondos::control_station {

class GlCameraTexture final : public CameraTexture {
 public:
  GlCameraTexture();
  ~GlCameraTexture() override;
  GlCameraTexture(const GlCameraTexture&) = delete;
  GlCameraTexture& operator=(const GlCameraTexture&) = delete;
  GlCameraTexture(GlCameraTexture&&) = delete;
  GlCameraTexture& operator=(GlCameraTexture&&) = delete;

  void upload(const std::uint8_t* rgba, int width, int height) override;
  [[nodiscard]] ImTextureID id() const override;

 private:
  unsigned int texture_ = 0;  // GLuint
};

}  // namespace ondos::control_station
