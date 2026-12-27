#include "app/widgets.h"

#include <algorithm>
#include <array>

#include "app/theme.h"

namespace ondos::control_station {
namespace {

// A point of an icon, as fractions of its size from its top left corner.
ImVec2 at(ImVec2 top_left, float size, float x_fraction, float y_fraction) {
  return {top_left.x + size * x_fraction, top_left.y + size * y_fraction};
}

constexpr float kHalf = 0.5F;
constexpr float kMinStroke = 1.5F;
constexpr float kStrokeOfSize = 1.0F / 8.0F;   // the tick, the cross and a ring
constexpr float kArcStrokeOfSize = 1.0F / 5.0F;
constexpr int kSetupArcs = 4;
constexpr float kQuarterTurn = 1.5708F;
constexpr float kSetupArcLength = 1.05F;  // radians
constexpr int kOctagon = 8;
// status_icon: the icon's size and its offset from the top of the line, as parts of the text size.
constexpr float kLineIconOfText = 0.82F;
constexpr float kLineIconTopOfText = 0.07F;

}  // namespace

float action_button_width(const char* label) {
  const theme::FontScope font(theme::fonts().bold, theme::kButtonSize);
  return ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0F;
}

float action_button_height() {
  const theme::FontScope font(theme::fonts().bold, theme::kButtonSize);
  return ImGui::GetFrameHeight();
}

bool action_button(const char* label, ImVec2 size, bool is_enabled) {
  const theme::FontScope font(theme::fonts().bold, theme::kButtonSize);
  const ImVec2 padding = ImGui::GetStyle().FramePadding;
  const ImVec2 label_size = ImGui::CalcTextSize(label, nullptr, true);
  const ImVec2 full{size.x > 0.0F ? size.x : label_size.x + padding.x * 2.0F, label_size.y + padding.y * 2.0F};
  if (is_enabled) {
    const ImVec2 corner = ImGui::GetCursorScreenPos();
    const ImVec2 shadow{theme::scaled(theme::kShadow), theme::scaled(theme::kShadow)};
    ImGui::GetWindowDrawList()->AddRectFilled(add(corner, shadow), add(add(corner, full), shadow),
                                              color_of(theme::kButtonShadow));
  }
  ImGui::BeginDisabled(!is_enabled);
  if (!is_enabled) {  // grey, not a pale blue, so only a button that can be pressed is blue
    ImGui::PushStyleColor(ImGuiCol_Button, theme::kControl);
  }
  ImGui::PushStyleColor(ImGuiCol_Text, is_enabled ? theme::kOnButton : theme::kText);
  const bool is_pressed = ImGui::Button(label, full);
  ImGui::PopStyleColor(is_enabled ? 1 : 2);
  ImGui::EndDisabled();
  return is_pressed;
}

void draw_icon(ImDrawList* draw_list, Icon icon, ImVec2 top_left, float size, ImU32 color, ImU32 inner) {
  const ImVec2 center = at(top_left, size, kHalf, kHalf);
  const float stroke = std::max(theme::scaled(kMinStroke), size * kStrokeOfSize);
  switch (icon) {
    case Icon::kOk: {
      draw_list->AddCircleFilled(center, size * 0.48F, color);
      const std::array<ImVec2, 3> tick{at(top_left, size, 0.28F, 0.52F), at(top_left, size, 0.44F, 0.68F),
                                       at(top_left, size, 0.73F, 0.35F)};
      draw_list->AddPolyline(tick.data(), static_cast<int>(tick.size()), inner, ImDrawFlags_None, stroke);
      break;
    }
    case Icon::kWarning:
      draw_list->AddTriangleFilled(at(top_left, size, kHalf, 0.04F), at(top_left, size, 1.0F, 0.94F),
                                   at(top_left, size, 0.0F, 0.94F), color);
      draw_list->AddRectFilled(at(top_left, size, 0.44F, 0.36F), at(top_left, size, 0.56F, 0.64F), inner);
      draw_list->AddRectFilled(at(top_left, size, 0.44F, 0.72F), at(top_left, size, 0.56F, 0.83F), inner);
      break;
    case Icon::kFault:
      draw_list->AddRectFilled(top_left, at(top_left, size, 1.0F, 1.0F), color);
      draw_list->AddLine(at(top_left, size, 0.28F, 0.28F), at(top_left, size, 0.72F, 0.72F), inner, stroke);
      draw_list->AddLine(at(top_left, size, 0.72F, 0.28F), at(top_left, size, 0.28F, 0.72F), inner, stroke);
      break;
    case Icon::kNone:
      draw_list->AddCircle(center, size * 0.40F, color, 0, stroke);
      break;
    case Icon::kSetup:
      for (int arc = 0; arc < kSetupArcs; ++arc) {
        const float start = static_cast<float>(arc) * kQuarterTurn;
        draw_list->PathArcTo(center, size * 0.40F, start, start + kSetupArcLength);
        draw_list->PathStroke(color, ImDrawFlags_None, size * kArcStrokeOfSize);
      }
      break;
    case Icon::kPlaying:
      draw_list->AddTriangleFilled(at(top_left, size, 0.15F, 0.05F), at(top_left, size, 0.95F, kHalf),
                                   at(top_left, size, 0.15F, 0.95F), color);
      break;
    case Icon::kPaused:
      draw_list->AddRectFilled(at(top_left, size, 0.12F, 0.06F), at(top_left, size, 0.40F, 0.94F), color);
      draw_list->AddRectFilled(at(top_left, size, 0.60F, 0.06F), at(top_left, size, 0.88F, 0.94F), color);
      break;
    case Icon::kEStop:
      draw_list->AddNgonFilled(center, size * 0.54F, color, kOctagon);
      draw_list->AddRectFilled(at(top_left, size, 0.25F, 0.41F), at(top_left, size, 0.75F, 0.59F), inner);
      break;
    case Icon::kFinished:  // not in the prototype, which has no finished game
      draw_list->AddRectFilled(at(top_left, size, 0.12F, 0.12F), at(top_left, size, 0.88F, 0.88F), color);
      break;
  }
}

Icon state_icon(msg::State state) {
  switch (state) {
    case msg::State::kSetup:
      return Icon::kSetup;
    case msg::State::kReady:
      return Icon::kNone;
    case msg::State::kPlaying:
      return Icon::kPlaying;
    case msg::State::kPaused:
      return Icon::kPaused;
    case msg::State::kEStop:
      return Icon::kEStop;
    case msg::State::kFinished:
      return Icon::kFinished;
  }
  return Icon::kNone;
}

const char* mode_label(msg::Mode mode) {
  switch (mode) {
    case msg::Mode::kGlove:
      return "Glove";
    case msg::Mode::kAi:
      return "AI";
    case msg::Mode::kSimple:
      return "PID";
  }
  return "";
}

void status_icon(StatusLevel level) {
  const float text = ImGui::GetFontSize();
  const float size = text * kLineIconOfText;
  const ImVec2 corner = ImGui::GetCursorScreenPos();
  const ImVec2 top_left{corner.x, corner.y + text * kLineIconTopOfText};
  const ImU32 inner = color_of(theme::kOnStatus);
  ImDrawList* draw_list = ImGui::GetWindowDrawList();
  switch (level) {
    case StatusLevel::kOk:
      draw_icon(draw_list, Icon::kOk, top_left, size, color_of(theme::kOk), inner);
      break;
    case StatusLevel::kWarning:
      draw_icon(draw_list, Icon::kWarning, top_left, size, color_of(theme::kWarn), inner);
      break;
    case StatusLevel::kFault:
      draw_icon(draw_list, Icon::kFault, top_left, size, color_of(theme::kFault), inner);
      break;
  }
  ImGui::Dummy(ImVec2(size, text));
  ImGui::SameLine();
}

void draw_frame(ImDrawList* draw_list, ImVec2 min, ImVec2 max, ImU32 color, float thickness) {
  draw_list->AddRectFilled(min, ImVec2(max.x, min.y + thickness), color);                          // top
  draw_list->AddRectFilled(ImVec2(min.x, max.y - thickness), max, color);                          // bottom
  draw_list->AddRectFilled(ImVec2(min.x, min.y + thickness), ImVec2(min.x + thickness, max.y - thickness), color);
  draw_list->AddRectFilled(ImVec2(max.x - thickness, min.y + thickness), ImVec2(max.x, max.y - thickness), color);
}

void draw_card(ImDrawList* draw_list, ImVec2 min, ImVec2 max, const ImVec4& fill) {
  draw_card(draw_list, min, max, fill, theme::kStroke);
}

void draw_card(ImDrawList* draw_list, ImVec2 min, ImVec2 max, const ImVec4& fill, const ImVec4& border) {
  draw_list->AddRectFilled(min, max, color_of(fill));
  draw_frame(draw_list, min, max, color_of(border), theme::scaled(theme::kLine));
}

}  // namespace ondos::control_station
