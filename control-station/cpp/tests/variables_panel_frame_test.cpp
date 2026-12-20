// VariablesPanel drawn headless and used with the mouse and keyboard as the operator would: every kind of control is
// drawn, a switch sends at once, a live slider sends at most 10 times a second while held and its final value when let
// go (IF-07), a slider that is not live sends only when let go, and a number is sent on Enter.
#include <gtest/gtest.h>
#include <imgui.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#include "app/variables_panel.h"
#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr char kWindowTitle[] = "Variables";
constexpr char kPlatform[] = "platform";
// One frame of the app: the bus delivers and the clock moves on by about kFrameTimeS.
constexpr milliseconds kFrame{17};
constexpr int kFirstFrames = 3;
constexpr int kDragFrames = 60;          // about one second
constexpr int kMaxLiveSendsPerSecond = 10;  // IF-07
constexpr float kInsideEdge = 2.0F;         // a point just inside the control

Json variable(std::string_view name, Json value, Json min = nullptr, Json max = nullptr, Json choices = nullptr,
              bool is_live = true) {
  return Json{{"name", name},   {"value", value},     {"default", value},   {"min", min},
              {"max", max},     {"choices", choices}, {"is_live", is_live}, {"description", "text"}};
}

Json platform_variables(bool is_slider_live = true) {
  return Json::array({variable("max_tilt_deg", 5.0, 0.0, 15.0, nullptr, is_slider_live),
                      variable("max_tilt_speed_deg_s", 30.0), variable("glove_gain", true),
                      variable("glove_deadzone_deg", 2, nullptr, nullptr, Json::array({1, 2, 3}))});
}

ImVec2 center_of(const ScreenRect& rect) { return {(rect.left + rect.right) / 2.0F, (rect.top + rect.bottom) / 2.0F}; }

class VariablesPanelFrameTest : public CsAppTest {
 protected:
  void publish_spec(Bus& writer, std::string_view key, const Json& variables) {
    writer.publish(topics::variables_spec(key), Json{{"variables", variables}});
    run_for(loop_, kSettle);
    draw_frames(kFirstFrames);
  }

  // One frame: the panel alone in a window that fills the display, as the app draws it in its dock slot.
  void draw_frame() {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = kDisplaySize;
    io.DeltaTime = kFrameTimeS;
    ImGui::NewFrame();
    panel_.update();
    ImGui::SetNextWindowPos({0.0F, 0.0F});
    ImGui::SetNextWindowSize(kDisplaySize);
    if (ImGui::Begin(kWindowTitle)) {
      panel_.draw();
    }
    ImGui::End();
    ImGui::Render();
    make_textures(ImGui::GetDrawData());
    run_for(loop_, kFrame);
  }

  void draw_frames(int count) {
    for (int frame = 0; frame < count; ++frame) {
      draw_frame();
    }
  }

  [[nodiscard]] ScreenRect rect_of(std::string_view key, std::string_view name) const {
    const std::optional<ScreenRect> rect = panel_.control_rect(key, name);
    EXPECT_TRUE(rect.has_value()) << name;
    return rect.value_or(ScreenRect{});
  }

  void move_mouse(ImVec2 point) {
    ImGui::GetIO().AddMousePosEvent(point.x, point.y);
    draw_frame();
  }

  void set_mouse_button(bool is_down) {
    ImGui::GetIO().AddMouseButtonEvent(ImGuiMouseButton_Left, is_down);
    draw_frame();
  }

  void click(ImVec2 point) {
    move_mouse(point);
    set_mouse_button(true);
    set_mouse_button(false);
  }

  void press_key(ImGuiKey key) {
    ImGuiIO& io = ImGui::GetIO();
    io.AddKeyEvent(key, true);
    draw_frame();
    io.AddKeyEvent(key, false);
    draw_frame();
  }

  // Drags the slider from its left end to past its right end in kDragFrames frames; returns the number of changes
  // sent while it was held.
  std::size_t drag_slider_across(std::string_view name) {
    const ScreenRect rect = rect_of(kPlatform, name);
    const float y = (rect.top + rect.bottom) / 2.0F;
    move_mouse({rect.left + kInsideEdge, y});
    set_mouse_button(true);
    const float width = rect.right - rect.left;
    for (int frame = 1; frame <= kDragFrames; ++frame) {
      move_mouse({rect.left + kInsideEdge + width * static_cast<float>(frame) / kDragFrames, y});
    }
    const std::size_t sent_while_held = changes().size();
    set_mouse_button(false);
    return sent_while_held;
  }

  // The values sent on cs/variables/platform, oldest first.
  static std::vector<Json> changes() {
    std::vector<Json> values;
    for (const fakes::PublishedMessage& published : fakes::published()) {
      if (published.topic == topics::cs_variables(kPlatform)) {
        values.push_back(published.message);
      }
    }
    return values;
  }

  HeadlessImGui imgui_;
  VariablesPanel panel_{app_bus_, sender_, ui_log_};
};

TEST_F(VariablesPanelFrameTest, EveryKindOfControlIsDrawn) {
  publish_spec(bridge_, kPlatform, platform_variables());
  publish_spec(app_bus_, "cs", Json::array({variable("recording_folder", "recordings")}));  // the app owns cs
  for (const std::string& name : panel_.names(kPlatform)) {
    const ScreenRect rect = rect_of(kPlatform, name);
    EXPECT_GT(rect.right, rect.left) << name;
    EXPECT_GT(rect.bottom, rect.top) << name;
  }
  const ScreenRect text = rect_of("cs", "recording_folder");
  EXPECT_GT(text.right, text.left);
}

TEST_F(VariablesPanelFrameTest, AClickOnTheSwitchSendsItsNewValue) {
  publish_spec(bridge_, kPlatform, platform_variables());
  const ScreenRect rect = rect_of(kPlatform, "glove_gain");
  click({rect.left + (rect.bottom - rect.top) / 2.0F, (rect.top + rect.bottom) / 2.0F});  // the box, left in the row
  const std::vector<Json> sent = changes();
  ASSERT_EQ(sent.size(), 1U);
  EXPECT_EQ(sent[0].at("glove_gain"), false);
  EXPECT_EQ(panel_.shown_value(kPlatform, "glove_gain"), Json(false));  // waiting for the bridge
}

TEST_F(VariablesPanelFrameTest, ALiveSliderSendsAtMostTenTimesASecondAndTheValueItIsLetGoAt) {
  publish_spec(bridge_, kPlatform, platform_variables());
  const std::size_t sent_while_held = drag_slider_across("max_tilt_deg");
  EXPECT_GE(sent_while_held, 2U);
  EXPECT_LE(sent_while_held, static_cast<std::size_t>(kMaxLiveSendsPerSecond + 1));  // the first send comes at once
  const std::vector<Json> sent = changes();
  ASSERT_FALSE(sent.empty());
  EXPECT_EQ(sent.back().at("max_tilt_deg"), 15);  // past the right end: max, a whole number with the default step
  EXPECT_LE(sent.size(), sent_while_held + 1);
  EXPECT_EQ(panel_.shown_value(kPlatform, "max_tilt_deg"), Json(15));
}

TEST_F(VariablesPanelFrameTest, ASliderThatIsNotLiveSendsOnlyWhenLetGo) {
  publish_spec(bridge_, kPlatform, platform_variables(false));
  EXPECT_EQ(drag_slider_across("max_tilt_deg"), 0U);
  const std::vector<Json> sent = changes();
  ASSERT_EQ(sent.size(), 1U);
  EXPECT_EQ(sent[0].at("max_tilt_deg"), 15);
}

TEST_F(VariablesPanelFrameTest, ANumberIsSentOnEnter) {
  publish_spec(bridge_, kPlatform, platform_variables());
  click(center_of(rect_of(kPlatform, "max_tilt_speed_deg_s")));
  ImGuiIO& io = ImGui::GetIO();
  io.AddKeyEvent(ImGuiMod_Ctrl, true);
  press_key(ImGuiKey_A);  // select the 30
  io.AddKeyEvent(ImGuiMod_Ctrl, false);
  draw_frame();
  io.AddInputCharactersUTF8("42");
  draw_frame();
  draw_frame();
  EXPECT_TRUE(changes().empty());  // nothing while typing: ImGui applies a typed number on Enter or focus loss
  press_key(ImGuiKey_Enter);
  const std::vector<Json> sent = changes();
  ASSERT_EQ(sent.size(), 1U);
  EXPECT_EQ(sent[0].at("max_tilt_speed_deg_s"), 42.0);
}

}  // namespace
}  // namespace ondos::control_station
