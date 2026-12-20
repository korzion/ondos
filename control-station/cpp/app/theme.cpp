#include "app/theme.h"

#include <implot.h>

#include <iostream>
#include <string>

namespace ondos::control_station::theme {
namespace {

Fonts loaded_fonts;

constexpr char kBodyFontFile[] = "Archivo-SemiBold.ttf";
constexpr char kBlackFontFile[] = "ArchivoBlack.ttf";
constexpr char kMonoFontFile[] = "JetBrainsMono.ttf";

// ImGui's atlas stops at a missing file, so every file is checked first.
ImFont* load_font(const std::filesystem::path& font_dir, const char* file, float size) {
  const std::filesystem::path path = font_dir / file;
  std::error_code error;
  if (!std::filesystem::is_regular_file(path, error)) {
    std::cerr << "cs_app: font " << path.string() << " not found, using ImGui's font for it" << std::endl;
    return nullptr;
  }
  return ImGui::GetIO().Fonts->AddFontFromFileTTF(path.string().c_str(), size);
}

// ImGui's light colours, then the design's: the colours the design does not name stay ImGui's.
void set_colors(ImGuiStyle& style) {
  ImGui::StyleColorsLight(&style);
  ImVec4* colors = style.Colors;
  colors[ImGuiCol_Text] = kInk;
  colors[ImGuiCol_TextDisabled] = kMuted;
  colors[ImGuiCol_WindowBg] = kPaper;
  colors[ImGuiCol_ChildBg] = kWhite;
  colors[ImGuiCol_PopupBg] = kWhite;
  colors[ImGuiCol_Border] = kInk;  // also the tabs' lines; App paints the gaps between panels as page
  colors[ImGuiCol_FrameBg] = kWhite;
  colors[ImGuiCol_FrameBgHovered] = kFieldHovered;
  colors[ImGuiCol_FrameBgActive] = kFieldActive;
  colors[ImGuiCol_TitleBg] = kPaper;  // the strip behind a panel's tabs
  colors[ImGuiCol_TitleBgActive] = kPaper;
  colors[ImGuiCol_MenuBarBg] = kPaper;
  colors[ImGuiCol_ScrollbarBg] = kSand;
  colors[ImGuiCol_ScrollbarGrab] = kInk;
  colors[ImGuiCol_ScrollbarGrabHovered] = kBlue;
  colors[ImGuiCol_ScrollbarGrabActive] = kBlueActive;
  colors[ImGuiCol_CheckMark] = kInk;
  colors[ImGuiCol_SliderGrab] = kBlue;
  colors[ImGuiCol_SliderGrabActive] = kBlueActive;
  colors[ImGuiCol_Button] = kYellow;
  colors[ImGuiCol_ButtonHovered] = kYellowHovered;
  colors[ImGuiCol_ButtonActive] = kYellowActive;
  colors[ImGuiCol_Header] = kYellow;  // the open menu, the chosen entry of a list
  colors[ImGuiCol_HeaderHovered] = kYellowHovered;
  colors[ImGuiCol_HeaderActive] = kYellowActive;
  colors[ImGuiCol_Separator] = kRule;
  colors[ImGuiCol_SeparatorHovered] = kBlue;  // also the gap between two docked panels while it is dragged
  colors[ImGuiCol_SeparatorActive] = kBlueActive;
  colors[ImGuiCol_Tab] = kTabUnselected;
  colors[ImGuiCol_TabHovered] = kYellowHovered;
  colors[ImGuiCol_TabSelected] = kWhite;
  colors[ImGuiCol_TabSelectedOverline] = kBlue;  // the panel that has the focus
  colors[ImGuiCol_TabDimmed] = kTabUnselected;
  colors[ImGuiCol_TabDimmedSelected] = kWhite;
  colors[ImGuiCol_TabDimmedSelectedOverline] = kInk;
  colors[ImGuiCol_DockingPreview] = rgb(0x2F62F0, 0.5F);
  colors[ImGuiCol_DockingEmptyBg] = kPaper;
  colors[ImGuiCol_TableHeaderBg] = kPaper;
  colors[ImGuiCol_TableBorderStrong] = kInk;
  colors[ImGuiCol_TableBorderLight] = kRule;
  colors[ImGuiCol_TableRowBgAlt] = rgb(0xF8F6F0);
}

void set_sizes(ImGuiStyle& style) {
  style.FontSizeBase = kBodySize;
  style.WindowPadding = ImVec2(18.0F, 16.0F);
  style.WindowRounding = 0.0F;
  style.WindowBorderSize = 0.0F;  // App draws the panels' frames, also around docked panels
  style.ChildRounding = 0.0F;
  style.ChildBorderSize = kLine;
  style.PopupRounding = 0.0F;
  style.PopupBorderSize = kLine;
  style.FramePadding = ImVec2(12.0F, 9.0F);
  style.FrameRounding = 0.0F;
  style.FrameBorderSize = kButtonLine;
  style.ItemSpacing = ImVec2(10.0F, 10.0F);
  style.ItemInnerSpacing = ImVec2(8.0F, 6.0F);
  style.CellPadding = ImVec2(8.0F, 4.0F);
  style.ScrollbarSize = 14.0F;
  style.ScrollbarRounding = 0.0F;
  style.GrabMinSize = 14.0F;
  style.GrabRounding = 0.0F;
  style.TabRounding = 0.0F;
  style.TabBorderSize = kButtonLine;
  style.TabBarBorderSize = 0.0F;    // the panel's frame is the line under the tabs
  style.TabBarOverlineSize = 4.0F;  // the blue line on the tab of the panel that has the focus
  style.SeparatorSize = kButtonLine;
  style.DockingSeparatorSize = kGap;  // the page between two docked panels
  style.DisabledAlpha = 0.45F;        // a button that cannot be pressed is pale
  style.WindowMenuButtonPosition = ImGuiDir_None;
}

// As the prototype's plots: white plot area, grey axis text and grid, a thin dark border.
void set_plot_style(const ImGuiStyle& imgui_style) {
  ImPlotStyle& style = ImPlot::GetStyle();
  style.PlotPadding = ImVec2(18.0F, 9.0F);
  style.LabelPadding = ImVec2(5.0F, 4.0F);
  style.PlotBorderSize = 1.0F;
  style.PlotMinSize = ImVec2(80.0F, 50.0F);
  style.Colors[ImPlotCol_FrameBg] = ImVec4(0.0F, 0.0F, 0.0F, 0.0F);
  style.Colors[ImPlotCol_PlotBg] = kWhite;
  style.Colors[ImPlotCol_AxisText] = imgui_style.Colors[ImGuiCol_TextDisabled];
  style.Colors[ImPlotCol_AxisGrid] = imgui_style.Colors[ImGuiCol_TableBorderLight];
}

}  // namespace

void load_fonts(const std::filesystem::path& font_dir) {
  loaded_fonts.body = load_font(font_dir, kBodyFontFile, kBodySize);
  loaded_fonts.black = load_font(font_dir, kBlackFontFile, kButtonSize);
  loaded_fonts.mono = load_font(font_dir, kMonoFontFile, kLogSize);
  ImGui::GetIO().FontDefault = loaded_fonts.body;
}

const Fonts& fonts() { return loaded_fonts; }

void apply_style() {
  ImGuiStyle& style = ImGui::GetStyle();
  set_colors(style);
  set_sizes(style);
  set_plot_style(style);
}

}  // namespace ondos::control_station::theme
