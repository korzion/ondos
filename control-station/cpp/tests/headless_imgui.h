// Dear ImGui and ImPlot without a window, for the tests that draw: set up as the null backend of Dear ImGui sets it,
// with a fixed display size and textures marked as made.
#pragma once

#include <imgui.h>
#include <implot.h>

namespace ondos::control_station {

inline constexpr ImVec2 kTestDisplaySize{1280.0F, 800.0F};
inline constexpr float kTestFrameTimeS = 1.0F / 60.0F;

// An ImGui and an ImPlot context for one test.
class HeadlessImGui {
 public:
  HeadlessImGui() {
    ImGui::CreateContext();
    ImPlot::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_DockingEnable;
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures | ImGuiBackendFlags_RendererHasVtxOffset;
  }
  ~HeadlessImGui() {
    ImPlot::DestroyContext();
    ImGui::DestroyContext();
  }
  HeadlessImGui(const HeadlessImGui&) = delete;
  HeadlessImGui& operator=(const HeadlessImGui&) = delete;
  HeadlessImGui(HeadlessImGui&&) = delete;
  HeadlessImGui& operator=(HeadlessImGui&&) = delete;

  // One frame: draw_content runs between ImGui::NewFrame() and ImGui::Render().
  template <typename DrawContent>
  void draw_frame(DrawContent draw_content, ImVec2 display_size = kTestDisplaySize) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = display_size;
    io.DeltaTime = kTestFrameTimeS;
    ImGui::NewFrame();
    draw_content();
    ImGui::Render();
    make_textures(ImGui::GetDrawData());
  }

 private:
  // The font textures ImGui asked for are "made", as a renderer would make them.
  static void make_textures(const ImDrawData* draw_data) {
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
};

}  // namespace ondos::control_station
