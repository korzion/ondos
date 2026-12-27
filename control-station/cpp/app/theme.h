// The look of the Control Station app: the layout, dark colours and IBM Plex fonts of the redesign (#327, December
// 2026). Dark grey surfaces, one blue for what can be pressed and for
// the focus, amber for warnings, and red only for the E-stop and faults. Every state also has a word or an icon shape,
// never a colour alone. Text is at least 4.5:1 against its background, icons and lines at least 3:1 (WCAG 2.1), except
// kRule, which only separates. Sizes are pixels at a display scale of 100 %; scaled() gives them on the screen in use.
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

// Surfaces, darkest first.
inline constexpr ImVec4 kPage = rgb(0x111316);            // the page around the panels, the gaps between them
inline constexpr ImVec4 kPanel = rgb(0x191C20);           // panels, pop-ups, the maze and the plot area
inline constexpr ImVec4 kRaised = rgb(0x1F2328);          // the top bar's cards, the strip behind a panel's tabs
inline constexpr ImVec4 kControl = rgb(0x262A30);         // inputs, lists, and a button that cannot be pressed
inline constexpr ImVec4 kControlHovered = rgb(0x30353C);
inline constexpr ImVec4 kControlActive = rgb(0x3A4048);
inline constexpr ImVec4 kRowAlternate = rgb(0x1D2025);    // every second row of a table

// Text and lines.
inline constexpr ImVec4 kText = rgb(0xE4E7EB);            // all ordinary text
inline constexpr ImVec4 kTextMuted = rgb(0x9AA2AC);       // secondary text, ImGui's disabled text, the plot axes
inline constexpr ImVec4 kStroke = rgb(0x707780);          // panel, card, button and bar borders
inline constexpr ImVec4 kRule = rgb(0x2C3138);            // thin lines that only separate: inside a panel, plot grid

// What can be pressed, and the focus.
inline constexpr ImVec4 kButton = rgb(0x2E68AD);          // a button that can be pressed
inline constexpr ImVec4 kButtonHovered = rgb(0x3A78C0);
inline constexpr ImVec4 kButtonActive = rgb(0x245A99);
inline constexpr ImVec4 kOnButton = rgb(0xFFFFFF);        // text on kButton
inline constexpr ImVec4 kButtonShadow = rgb(0x0A0B0D);    // the hard edge under a button that can be pressed
inline constexpr ImVec4 kAccent = rgb(0x5B9BE3);          // the focus, a slider, the progress, a dragged line
inline constexpr ImVec4 kAccentStrong = rgb(0x79AEEA);    // the accent where it must stand out from kAccent
inline constexpr ImVec4 kSelection = rgb(0x24405F);       // the open menu, the chosen entry of a list
inline constexpr ImVec4 kSelectionHovered = rgb(0x2B4C70);

// States.
inline constexpr ImVec4 kOk = rgb(0x4FB37A);              // the OK icon
inline constexpr ImVec4 kWarn = rgb(0xE7A94B);            // a warning: its text, icon and card frame
inline constexpr ImVec4 kWarnBackground = rgb(0x33291A);  // the top bar's warning card while a warning is on
inline constexpr ImVec4 kFault = rgb(0xEA6155);           // a missing source or a fault: its text and icon
inline constexpr ImVec4 kOnStatus = kPage;                // the tick, mark or cross inside a state icon
inline constexpr ImVec4 kEStop = rgb(0xD0342B);           // the E-stop, nothing else
inline constexpr ImVec4 kEStopHovered = rgb(0xB92D25);
inline constexpr ImVec4 kEStopActive = rgb(0x9E261F);
inline constexpr ImVec4 kOnEStop = rgb(0xFFFFFF);         // text on kEStop

// The maze (MazeView) and the plots.
inline constexpr ImVec4 kWall = rgb(0xD9DDE2);
inline constexpr ImVec4 kStartCell = rgb(0x2A2F36);
inline constexpr ImVec4 kExit = rgb(0x3E8E5E);            // the maze's exit and the chosen target
inline constexpr ImVec4 kRoute = kAccent;                 // the planned route
inline constexpr ImVec4 kRouteLine = kPage;               // the line along the route, so it stands out on the exit
inline constexpr ImVec4 kBall = kText;
inline constexpr ImVec4 kBallLine = kPage;                // the line around the ball, so it stands out on the route
inline constexpr ImVec4 kWallHit = kWarn;                 // a wall hit is an event, not a fault
inline constexpr ImVec4 kPlotOrange = rgb(0xE39B4C);      // the plot lines after kAccent
inline constexpr ImVec4 kPlotTeal = rgb(0x4DB6AC);
inline constexpr ImVec4 kPlotViolet = rgb(0xB79CE0);

// The Twin (#332). Its view is a little lighter than the panel, so the black plate stands out; the real parts keep
// their colours (mechanical design v4: black plate and outer wall, white inner walls).
inline constexpr ImVec4 kTwinView = rgb(0x2A3038);
inline constexpr ImVec4 kTwinText = kText;                // texts and side labels on the view
inline constexpr ImVec4 kTwinPlate = rgb(0x161616);
inline constexpr ImVec4 kTwinOuterWall = rgb(0x101010);
inline constexpr ImVec4 kTwinInnerWall = rgb(0xF2F2F2);
inline constexpr ImVec4 kTwinBall = rgb(0xB9C0C8);         // a steel ball until its real colour is chosen (C)
inline constexpr ImVec4 kTwinBallHighlight = rgb(0xFFFFFF);

// The screen's display scale (Windows: 150 % is 1.5), set by apply_style(). 1 until then, so also in the tests. Font
// sizes passed to FontScope are scaled by ImGui (style.FontScaleDpi); every other size of the app goes through scaled().
float ui_scale();
inline float scaled(float size) { return size * ui_scale(); }
inline ImVec2 scaled(ImVec2 size) { return {scaled(size.x), scaled(size.y)}; }

inline constexpr float kLine = 3.0F;        // panel and card borders
inline constexpr float kButtonLine = 2.0F;  // button, list and progress bar borders
inline constexpr float kShadow = 3.0F;      // the hard edge under a button that can be pressed (kButtonShadow)
inline constexpr float kGap = 16.0F;        // page margin, and the space between cards and between panels

// Text sizes (ascent + descent).
inline constexpr float kBodySize = 18.0F;     // IBM Plex Sans Medium: all ordinary text
inline constexpr float kHeadingSize = 20.0F;  // IBM Plex Sans SemiBold: the progress in the Game panel
inline constexpr float kButtonSize = 17.0F;   // IBM Plex Sans SemiBold
inline constexpr float kLogSize = 20.0F;      // IBM Plex Mono
inline constexpr float kPlotTextSize = 16.0F;  // IBM Plex Mono: a plot's title, axes and legend
inline constexpr float kClockSize = 22.0F;    // IBM Plex Mono: the game time in the top bar
inline constexpr float kStateSize = 20.0F;    // IBM Plex Sans SemiBold: the state, mode, percentage and a warning
inline constexpr float kLabelSize = 15.0F;    // IBM Plex Sans Medium: the small labels of the top bar
inline constexpr float kEStopSize = 22.0F;    // IBM Plex Sans SemiBold

// The fonts of the design. A font whose file is missing stays null; PushFont(nullptr, size) then keeps ImGui's
// default font (also in the tests, which load no font).
struct Fonts {
  ImFont* body = nullptr;  // IBM Plex Sans Medium, the default font
  ImFont* bold = nullptr;  // IBM Plex Sans SemiBold: buttons, headings, the top bar's large text
  ImFont* mono = nullptr;  // IBM Plex Mono: the log
};

// Loads the fonts from font_dir (control-station/cpp/app/fonts) and makes IBM Plex Sans Medium the default. Prints the
// missing files on stderr; the app still runs with ImGui's font.
void load_fonts(const std::filesystem::path& font_dir);
const Fonts& fonts();

// The ImGui and ImPlot colours and sizes of the design at a display scale (1 is 100 %). Needs the ImPlot context.
void apply_style(float scale);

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
