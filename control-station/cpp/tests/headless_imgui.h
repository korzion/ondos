// Dear ImGui without a window, for the tests that draw panels (review of #405): set up as its null backend sets it, a
// fixed display size, and textures marked as made, as a renderer would make them.
#pragma once

#include <imgui.h>

namespace ondos::control_station {

inline constexpr ImVec2 kDisplaySize{1280.0F, 800.0F};
inline constexpr float kFrameTimeS = 1.0F / 60.0F;

// An ImGui context for one test, set up as the null backend of Dear ImGui sets it.
class HeadlessImGui {
 public:
  HeadlessImGui() {
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
  }
  ~HeadlessImGui() { ImGui::DestroyContext(); }
  HeadlessImGui(const HeadlessImGui&) = delete;
  HeadlessImGui& operator=(const HeadlessImGui&) = delete;
  HeadlessImGui(HeadlessImGui&&) = delete;
  HeadlessImGui& operator=(HeadlessImGui&&) = delete;
};

// The font textures ImGui asked for are "made", as a renderer would make them.
inline void make_textures(const ImDrawData* draw_data) {
  if (draw_data->Textures == nullptr) {
    return;
  }
  for (ImTextureData* texture : *draw_data->Textures) {
    if (texture->Status == ImTextureStatus_WantDestroy) {
      texture->SetTexID(ImTextureID_Invalid);
      texture->SetStatus(ImTextureStatus_Destroyed);
    } else if (texture->Status != ImTextureStatus_OK) {
      texture->SetStatus(ImTextureStatus_OK);
    }
  }
}

}  // namespace ondos::control_station
