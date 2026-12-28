// The pieces of the design (#327) that ImGui has no widget for, as in Arif's prototype (widgets.h of
// ui-design-prototype.zip). Each one is an ordinary ImGui item: it takes its place in the layout, and a click on a
// button is an ImGui click.
#pragma once

#include <imgui.h>

#include "ondos/generated/messages.h"

namespace ondos::control_station {

inline ImVec2 add(ImVec2 a, ImVec2 b) { return {a.x + b.x, a.y + b.y}; }
// A colour as the draw list takes it, with the style's alpha (pale inside BeginDisabled).
inline ImU32 color_of(const ImVec4& color) { return ImGui::GetColorU32(color); }

// A design button in IBM Plex Sans SemiBold. One that can be pressed is blue, with a hard dark edge 3 px to the
// lower right; one that cannot is grey and pale (ImGui's disabled look). A size.x of 0 takes the text's width. True on
// the click that presses it.
bool action_button(const char* label, ImVec2 size, bool is_enabled);
// The width action_button gives a label when size.x is 0.
float action_button_width(const char* label);
// The height of every action_button.
float action_button_height();

// Drawn shapes, so no symbol font is needed; the shape carries the meaning, not only the colour. color fills the
// shape, inner draws the mark inside it (the tick, the "!", the cross, the bar).
//   kOk: a circle with a tick.        kWarning: a triangle with "!".   kFault: a square with a cross.
//   kNone: a ring (also ready).       kSetup: four arcs.               kPlaying: a triangle.
//   kPaused: two bars.                kEStop: an octagon with a bar.   kFinished: a square.
enum class Icon { kOk, kWarning, kFault, kNone, kSetup, kPlaying, kPaused, kEStop, kFinished };
void draw_icon(ImDrawList* draw_list, Icon icon, ImVec2 top_left, float size, ImU32 color, ImU32 inner);
// The icon of a game state.
Icon state_icon(msg::State state);

// The name of a mode on the screen: Glove, AI or PID. On the bus the PID mode is called simple (design, D.5).
const char* mode_label(msg::Mode mode);

enum class StatusLevel { kOk, kWarning, kFault };

// The icon of a level, the height of the current text, then the cursor on the same line: green OK, amber warning,
// red fault.
void status_icon(StatusLevel level);

// A line of the given thickness just inside the rectangle, so neighbouring rectangles never share a pixel.
void draw_frame(ImDrawList* draw_list, ImVec2 min, ImVec2 max, ImU32 color, float thickness);

// A flat card: fill and a border, kStroke unless another colour is given.
void draw_card(ImDrawList* draw_list, ImVec2 min, ImVec2 max, const ImVec4& fill);
void draw_card(ImDrawList* draw_list, ImVec2 min, ImVec2 max, const ImVec4& fill, const ImVec4& border);

}  // namespace ondos::control_station
