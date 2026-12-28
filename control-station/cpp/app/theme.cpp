#include "app/theme.h"

#include <implot.h>

#include <initializer_list>
#include <iostream>
#include <string>

namespace ondos::control_station::theme {
namespace {

Fonts loaded_fonts;
float display_scale = 1.0F;

constexpr char kBodyFontFile[] = "IBMPlexSans-Medium.ttf";
constexpr char kBoldFontFile[] = "IBMPlexSans-SemiBold.ttf";
constexpr char kMonoFontFile[] = "IBMPlexMono-Regular.ttf";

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

// ImGui's dark colours, then the design's: the colours the design does not name stay ImGui's.
void set_colors(ImGuiStyle& style) {
  ImGui::StyleColorsDark(&style);
  ImVec4* colors = style.Colors;
  colors[ImGuiCol_Text] = kText;
  colors[ImGuiCol_TextDisabled] = kTextMuted;
  colors[ImGuiCol_WindowBg] = kPage;
  colors[ImGuiCol_ChildBg] = kPanel;
  colors[ImGuiCol_PopupBg] = kRaised;
  colors[ImGuiCol_Border] = kStroke;  // also the tabs' lines; App paints the gaps between panels as page
  colors[ImGuiCol_FrameBg] = kControl;
  colors[ImGuiCol_FrameBgHovered] = kControlHovered;
  colors[ImGuiCol_FrameBgActive] = kControlActive;
  colors[ImGuiCol_TitleBg] = kRaised;  // the strip behind a panel's tabs
  colors[ImGuiCol_TitleBgActive] = kRaised;
  colors[ImGuiCol_MenuBarBg] = kPage;  // the menu bar and the top bar are one dark strip
  colors[ImGuiCol_ScrollbarBg] = kPanel;
  colors[ImGuiCol_ScrollbarGrab] = kControlActive;
  colors[ImGuiCol_ScrollbarGrabHovered] = kStroke;
  colors[ImGuiCol_ScrollbarGrabActive] = kAccent;
  colors[ImGuiCol_CheckMark] = kAccentStrong;
  colors[ImGuiCol_SliderGrab] = kAccent;
  colors[ImGuiCol_SliderGrabActive] = kAccentStrong;
  colors[ImGuiCol_Button] = kButton;
  colors[ImGuiCol_ButtonHovered] = kButtonHovered;
  colors[ImGuiCol_ButtonActive] = kButtonActive;
  colors[ImGuiCol_Header] = kSelection;  // the open menu, the chosen entry of a list
  colors[ImGuiCol_HeaderHovered] = kSelectionHovered;
  colors[ImGuiCol_HeaderActive] = kSelection;
  colors[ImGuiCol_Separator] = kRule;
  colors[ImGuiCol_SeparatorHovered] = kAccent;  // also the gap between two docked panels while it is dragged
  colors[ImGuiCol_SeparatorActive] = kAccentStrong;
  colors[ImGuiCol_Tab] = kRaised;
  colors[ImGuiCol_TabHovered] = kControlHovered;
  colors[ImGuiCol_TabSelected] = kPanel;
  colors[ImGuiCol_TabSelectedOverline] = kAccent;  // the panel that has the focus
  colors[ImGuiCol_TabDimmed] = kRaised;
  colors[ImGuiCol_TabDimmedSelected] = kPanel;
  colors[ImGuiCol_TabDimmedSelectedOverline] = kStroke;
  colors[ImGuiCol_DockingPreview] = ImVec4(kAccent.x, kAccent.y, kAccent.z, 0.5F);
  colors[ImGuiCol_DockingEmptyBg] = kPage;
  colors[ImGuiCol_TableHeaderBg] = kRaised;
  colors[ImGuiCol_TableBorderStrong] = kStroke;
  colors[ImGuiCol_TableBorderLight] = kRule;
  colors[ImGuiCol_TableRowBgAlt] = kRowAlternate;
}

void set_sizes(ImGuiStyle& style) {
  style.FontSizeBase = kBodySize;
  style.WindowPadding = scaled(ImVec2(18.0F, 16.0F));
  style.WindowRounding = 0.0F;
  style.WindowBorderSize = 0.0F;  // App draws the panels' frames, also around docked panels
  style.ChildRounding = 0.0F;
  style.ChildBorderSize = scaled(kLine);
  style.PopupRounding = 0.0F;
  style.PopupBorderSize = scaled(kLine);
  style.FramePadding = scaled(ImVec2(12.0F, 9.0F));
  style.FrameRounding = 0.0F;
  style.FrameBorderSize = scaled(kButtonLine);
  style.ItemSpacing = scaled(ImVec2(10.0F, 10.0F));
  style.ItemInnerSpacing = scaled(ImVec2(8.0F, 6.0F));
  style.CellPadding = scaled(ImVec2(8.0F, 4.0F));
  style.ScrollbarSize = scaled(14.0F);
  style.ScrollbarRounding = 0.0F;
  style.GrabMinSize = scaled(14.0F);
  style.GrabRounding = 0.0F;
  style.TabRounding = 0.0F;
  style.TabBorderSize = scaled(kButtonLine);
  style.TabBarBorderSize = 0.0F;    // the panel's frame is the line under the tabs
  style.TabBarOverlineSize = scaled(4.0F);  // the blue line on the tab of the panel that has the focus
  style.SeparatorSize = scaled(kButtonLine);
  style.DockingSeparatorSize = scaled(kGap);  // the page between two docked panels
  style.DisabledAlpha = 0.45F;        // a button that cannot be pressed is pale
  style.WindowMenuButtonPosition = ImGuiDir_None;
}

// As the prototype's plots, in the dark colours: the panel's colour behind the lines, grey axis text and grid.
void set_plot_style(const ImGuiStyle& imgui_style) {
  ImPlotStyle& style = ImPlot::GetStyle();
  style.PlotPadding = scaled(ImVec2(18.0F, 9.0F));
  style.LabelPadding = scaled(ImVec2(5.0F, 4.0F));
  style.PlotBorderSize = scaled(1.0F);
  style.PlotMinSize = scaled(ImVec2(80.0F, 50.0F));
  // ImPlot's own sizes, which the design does not set: its defaults at the screen's scale.
  const ImPlotStyle defaults;
  for (ImVec2 ImPlotStyle::*size :
       {&ImPlotStyle::MajorTickLen, &ImPlotStyle::MinorTickLen, &ImPlotStyle::MajorTickSize,
        &ImPlotStyle::MinorTickSize, &ImPlotStyle::MajorGridSize, &ImPlotStyle::MinorGridSize,
        &ImPlotStyle::LegendPadding, &ImPlotStyle::LegendInnerPadding, &ImPlotStyle::LegendSpacing,
        &ImPlotStyle::MousePosPadding, &ImPlotStyle::AnnotationPadding}) {
    style.*size = scaled(defaults.*size);
  }
  style.Colors[ImPlotCol_FrameBg] = ImVec4(0.0F, 0.0F, 0.0F, 0.0F);
  style.Colors[ImPlotCol_PlotBg] = kPanel;
  style.Colors[ImPlotCol_AxisText] = imgui_style.Colors[ImGuiCol_TextDisabled];
  style.Colors[ImPlotCol_AxisGrid] = imgui_style.Colors[ImGuiCol_TableBorderLight];
}

}  // namespace

void load_fonts(const std::filesystem::path& font_dir) {
  loaded_fonts.body = load_font(font_dir, kBodyFontFile, kBodySize);
  loaded_fonts.bold = load_font(font_dir, kBoldFontFile, kButtonSize);
  loaded_fonts.mono = load_font(font_dir, kMonoFontFile, kLogSize);
  ImGui::GetIO().FontDefault = loaded_fonts.body;
}

const Fonts& fonts() { return loaded_fonts; }

float ui_scale() { return display_scale; }

void apply_style(float scale) {
  display_scale = scale;
  ImGuiStyle& style = ImGui::GetStyle();
  style.FontScaleDpi = scale;  // every font size, also those of FontScope
  set_colors(style);
  set_sizes(style);
  set_plot_style(style);
}

}  // namespace ondos::control_station::theme
