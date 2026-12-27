// TopicHealthMonitor in the whole app, drawn without a window (review of #429): at the default window size the Status
// column has room for its text, and a missing game/state turns on "No GameManager" and disables the game buttons while
// the E-stop stays enabled.
#include <gtest/gtest.h>
#include <imgui.h>
#include <imgui_internal.h>  // the table of the panel

#include <cstdlib>
#include <string>
#include <string_view>

#include "app/app.h"
#include "app/theme.h"
#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

// Longer than every max delay of game/state and the app's bus status check (250 ms).
constexpr milliseconds kPastGameStateMaxDelay{500};
constexpr int kLayoutFrames = 3;
constexpr char kPanelWindow[] = "TopicHealth";
constexpr int kStatusColumn = 2;

void set_environment(const char* name, const std::string& value) {
#ifdef _WIN32
  _putenv_s(name, value.c_str());
#else
  setenv(name, value.c_str(), 1);
#endif
}

// The UI log of the app under test; the variable is read when the app is created.
class UiLogFile {
 public:
  UiLogFile() { set_environment(kUiLogEnvironment, file_.path().string()); }
  ~UiLogFile() { set_environment(kUiLogEnvironment, ""); }
  UiLogFile(const UiLogFile&) = delete;
  UiLogFile& operator=(const UiLogFile&) = delete;

  // The last logged line of a kind whose field has the value; null if there is none.
  [[nodiscard]] Json last_line(std::string_view kind, const char* field, std::string_view value) const {
    Json found;
    for (const Json& line : file_.json_lines()) {
      if (line.at("kind").get<std::string>() == kind && line.at(field).get<std::string>() == value) {
        found = line;
      }
    }
    return found;
  }

 private:
  TemporaryFile file_{"ui.jsonl"};
};

// The app with the fonts of the design, at the default window size.
class TopicHealthAppTest : public ::testing::Test {
 protected:
  TopicHealthAppTest() {
    theme::apply_style(1.0F);  // a screen at 100 % display scale
    theme::load_fonts(ONDOS_CS_FONT_DIR);
    app_.start();
    run_for(loop_, kPastGameStateMaxDelay);
    draw_frames();
  }

  void draw_frames() {
    for (int frame = 0; frame < kLayoutFrames; ++frame) {
      imgui_.draw_frame([this] { app_.draw_frame(); });
    }
  }

  // The panel is a tab behind another one at start; a hidden panel keeps no current table.
  void show_panel() {
    imgui_.draw_frame([this] {
      ImGui::SetWindowFocus(kPanelWindow);
      app_.draw_frame();
    });
    draw_frames();
  }

  // The fonts belong to this test's ImGui context: the next test must not keep them.
  ~TopicHealthAppTest() override { theme::load_fonts({}); }

  static const ImGuiTable* panel_table() {
    ImPool<ImGuiTable>& tables = ImGui::GetCurrentContext()->Tables;
    for (int index = 0; index < tables.GetMapSize(); ++index) {
      const ImGuiTable* table = tables.TryGetMapData(index);
      if (table != nullptr && std::string_view(table->OuterWindow->Name).rfind(kPanelWindow, 0) == 0) {
        return table;
      }
    }
    return nullptr;
  }

  FakeBrokerReset reset_;
  HeadlessImGui imgui_;
  UiLogFile ui_log_;
  EventLoop loop_;
  Bus bus_{loop_, std::string(kCsAppProgram)};
  App app_{loop_, bus_};
};

TEST_F(TopicHealthAppTest, TheStatusColumnFitsItsTextAtTheDefaultWindowSize) {
  show_panel();
  const ImGuiWindow* panel = ImGui::FindWindowByName(kPanelWindow);
  ASSERT_NE(panel, nullptr);
  ASSERT_TRUE(panel->DockTabIsVisible);
  const ImGuiTable* table = panel_table();
  ASSERT_NE(table, nullptr);
  const theme::FontScope font(theme::fonts().body, theme::kBodySize);
  const float icon = theme::kBodySize + ImGui::GetStyle().ItemSpacing.x;
  EXPECT_GE(table->Columns[kStatusColumn].WidthGiven, icon + ImGui::CalcTextSize("Missing").x);
}

TEST_F(TopicHealthAppTest, AMissingGameStateStopsTheGameButtonsButNotTheEStop) {
  EXPECT_EQ(ui_log_.last_line("banner", "banner", "no_game_manager").at("is_on"), true);
  EXPECT_TRUE(ui_log_.last_line("buttons", "panel", "start_tab").at("enabled").empty());
  EXPECT_FALSE(ui_log_.last_line("buttons", "panel", "top_bar").at("enabled").empty());
}

}  // namespace
}  // namespace ondos::control_station
