// The look of the Control Station app: Arif's design on #327, "Blocks", with the values of his prototype
// (theme_a.h of ui-design-prototype.zip on #327). A light page with thick dark lines, one yellow for the buttons that
// can be pressed, blue for the game time, and red only for the E-stop and faults. Every state also has a word or an
// icon shape, never a colour alone. Sizes are pixels of a 1920x1080 screen, the size of the design.
#pragma once

#include <imgui.h>

#include <filesystem>

namespace ondos::control_station::theme {

// An sRGB colour written as 0xRRGGBB, as the design gives it.
constexpr ImVec4 rgb(unsigned int hex, float alpha = 1.0F) {
  constexpr float kChannelMax = 255.0F;
  return {static_cast<float>((hex >> 16U) & 0xFFU) / kChannelMax, static_cast<float>((hex >> 8U) & 0xFFU) / kChannelMax,
          static_cast<float>(hex & 0xFFU) / kChannelMax, alpha};
}

inline constexpr ImVec4 kPaper = rgb(0xF2EFE6);           // the page around the panels
inline constexpr ImVec4 kInk = rgb(0x111111);             // text and lines
inline constexpr ImVec4 kWhite = rgb(0xFFFFFF);           // panels and cards
inline constexpr ImVec4 kMuted = rgb(0x5F5B50);           // secondary text, ImGui's disabled text
inline constexpr ImVec4 kSand = rgb(0xE4DFD0);            // the start cell, the scrollbar's track
inline constexpr ImVec4 kRule = rgb(0xCFC8B4);            // thin lines inside a panel
inline constexpr ImVec4 kTabUnselected = rgb(0xDDD7C5);
inline constexpr ImVec4 kYellow = rgb(0xFFD60A);          // a button that can be pressed; the progress card
inline constexpr ImVec4 kYellowHovered = rgb(0xFFE24D);
inline constexpr ImVec4 kYellowActive = rgb(0xE0B800);
inline constexpr ImVec4 kFieldHovered = rgb(0xFFF3B0);    // an input or a list under the mouse
inline constexpr ImVec4 kFieldActive = rgb(0xFFE566);
inline constexpr ImVec4 kBlue = rgb(0x2F62F0);            // the time and state card, the focus, a dragged line
inline constexpr ImVec4 kBlueActive = rgb(0x1E49C4);
inline constexpr ImVec4 kRed = rgb(0xDE1F14);             // the E-stop, nothing else
inline constexpr ImVec4 kRedHovered = rgb(0xC81B11);
inline constexpr ImVec4 kRedActive = rgb(0xA8140C);
inline constexpr ImVec4 kFault = rgb(0xC4170D);           // a missing source or a fault: its text and icon
inline constexpr ImVec4 kGreen = rgb(0x12813A);           // the OK icon
inline constexpr ImVec4 kExit = rgb(0x9BE5B4);            // the maze's exit and the chosen target
inline constexpr ImVec4 kRoute = rgb(0xF03DB8);           // the planned route in the maze
inline constexpr ImVec4 kAmber = rgb(0xB85F00);           // the second line of a plot (the first is blue)

// The Twin (#332). Its view stays dark, so the black plate stands out; the real parts keep their colours (mechanical
// design v4: black plate and outer wall, white inner walls). Text on the view is light, so it can be read there.
inline constexpr ImVec4 kTwinView = rgb(0x2A3038);
inline constexpr ImVec4 kTwinText = kPaper;               // texts and side labels on the dark view
inline constexpr ImVec4 kTwinPlate = rgb(0x161616);
inline constexpr ImVec4 kTwinOuterWall = rgb(0x101010);
inline constexpr ImVec4 kTwinInnerWall = rgb(0xF2F2F2);
inline constexpr ImVec4 kTwinBall = rgb(0xB9C0C8);         // a steel ball until its real colour is chosen (C)
inline constexpr ImVec4 kTwinBallHighlight = kWhite;

inline constexpr float kLine = 3.0F;        // panel and card borders
inline constexpr float kButtonLine = 2.0F;  // button, list and progress bar borders
inline constexpr float kShadow = 3.0F;      // the hard edge under a button that can be pressed
inline constexpr float kGap = 16.0F;        // page margin, and the space between cards and between panels

// Text sizes (ascent + descent).
inline constexpr float kBodySize = 18.0F;     // Archivo SemiBold: all ordinary text
inline constexpr float kHeadingSize = 20.0F;  // Archivo Black: "Log", the progress in the Game panel
inline constexpr float kButtonSize = 16.0F;   // Archivo Black
inline constexpr float kLogSize = 20.0F;      // JetBrains Mono
inline constexpr float kPlotTextSize = 16.0F; // JetBrains Mono: a plot's title, axes and legend
inline constexpr float kClockSize = 70.0F;    // Archivo Black: the game time
inline constexpr float kStateSize = 30.0F;    // Archivo Black: the state, the percentage, a warning
inline constexpr float kEStopSize = 50.0F;    // Archivo Black

// The fonts of the design. A font whose file is missing stays null; PushFont(nullptr, size) then keeps ImGui's
// default font (also in the tests, which load no font).
struct Fonts {
  ImFont* body = nullptr;   // Archivo SemiBold, the default font
  ImFont* black = nullptr;  // Archivo Black: buttons, headings, the top bar's large text
  ImFont* mono = nullptr;   // JetBrains Mono: the log
};

// Loads the fonts from font_dir (control-station/cpp/app/fonts) and makes Archivo SemiBold the default. Prints the
// missing files on stderr; the app still runs with ImGui's font.
void load_fonts(const std::filesystem::path& font_dir);
const Fonts& fonts();

// The ImGui and ImPlot colours and sizes of the design. Needs the ImPlot context.
void apply_style();

// A font and size for one scope.
class FontScope {
 public:
  FontScope(ImFont* font, float size) { ImGui::PushFont(font, size); }
  ~FontScope() { ImGui::PopFont(); }
  FontScope(const FontScope&) = delete;
  FontScope& operator=(const FontScope&) = delete;
  FontScope(FontScope&&) = delete;
  FontScope& operator=(FontScope&&) = delete;
};

}  // namespace ondos::control_station::theme
