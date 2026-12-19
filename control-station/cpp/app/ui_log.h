// UI log of the app (tests E-T2, E-T3, E-T4 and E-T16), on when ONDOS_UI_LOG names a file. The lines are those of
// the TypeScript app (control-station/src/common/uiLog.ts), with one change for the one-page app (#327): the layout
// line lists "panels" (was "tabs"); each panel reports its own controls. The game buttons keep their panel name
// "start_tab", because E-T2 reads it (run_test.py UI_LOG_PANELS); PORTING section 9 keeps the lines tests read.
// VariablesPanel (#329) adds the variable_built, variable_value and variable_removed lines here.
//
// t_s is now_s() (clock.h), the laptop clock of IF-03.
#pragma once

#include <functional>
#include <map>
#include <string>
#include <string_view>
#include <vector>

#include "app/test_log.h"

namespace ondos::control_station {

inline constexpr char kUiLogEnvironment[] = "ONDOS_UI_LOG";

// The part of the window whose buttons a "buttons" line describes.
enum class ButtonPanel { kGamePanel, kTopBar };

// A panel as the layout line shows it: its window title and its controls, in the order they appear. A button is
// its text, a choice list "<select>" and any other input "<input TYPE>", as in the TypeScript app.
struct ShownPanel {
  std::string title;
  std::vector<std::string> controls;
};

class UiLog {
 public:
  explicit UiLog(TestLog log);

  // A change of the enabled buttons of one panel (E-T2). A call that changes nothing writes no line.
  void log_buttons(ButtonPanel panel, const std::vector<std::string>& enabled);

  // A button press (E-T3), logged before its command is sent. Every press is logged.
  void log_click(std::string_view command);

  // A banner of the top bar turned on or off (E-T4). Only changes are logged; the first call of every banner is
  // logged, so its start is known.
  void log_banner(std::string_view banner, bool is_on);

  // The controls of the top bar and of every panel, open or closed, once at start before any bus message (E-T16).
  void log_layout(const std::vector<std::string>& top_bar, const std::vector<ShownPanel>& panels);

 private:
  TestLog log_;
  std::map<ButtonPanel, std::vector<std::string>> last_buttons_;
  std::map<std::string, bool, std::less<>> last_banners_;
};

}  // namespace ondos::control_station
