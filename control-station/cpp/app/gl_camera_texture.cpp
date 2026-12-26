#include "app/gl_camera_texture.h"

// GLFW includes the system's OpenGL header. Only OpenGL 1.1 functions are used here, which every OpenGL library
// exports without a loader (the window's 3.3 core context has them too).
#include <GLFW/glfw3.h>

#include <cstdint>

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F  // OpenGL 1.2; the Windows header stops at 1.1
#endif

namespace ondos::control_station {

GlCameraTexture::GlCameraTexture() {
  GLuint texture = 0;
  glGenTextures(1, &texture);
  texture_ = texture;
  glBindTexture(GL_TEXTURE_2D, texture_);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

GlCameraTexture::~GlCameraTexture() {
  const GLuint texture = texture_;
  glDeleteTextures(1, &texture);
}

void GlCameraTexture::upload(const std::uint8_t* rgba, int width, int height) {
  glBindTexture(GL_TEXTURE_2D, texture_);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

ImTextureID GlCameraTexture::id() const { return static_cast<ImTextureID>(texture_); }

}  // namespace ondos::control_station
