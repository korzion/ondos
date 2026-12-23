// UI log of the app (tests E-T2, E-T3, E-T4 and E-T16), on when ONDOS_UI_LOG names a file. The lines are those of
// the TypeScript app (control-station/src/common/uiLog.ts), with one change for the one-page app (#327): the layout
// line lists "panels" (was "tabs"); each panel reports its own controls. The game buttons keep their panel name
// "start_tab", because E-T2 reads it (run_test.py UI_LOG_PANELS); PORTING section 9 keeps the lines tests read.
// VariablesPanel (#329) writes the variable_built, variable_value and variable_removed lines of E-T5.
//
// t_s is now_s() (clock.h), the laptop clock of IF-03.
#pragma once

#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/test_log.h"
#include "ondos/json.h"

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

// The kinds of control VariablesPanel builds for a variable (E-T5), logged by the TypeScript app's names.
enum class VariableControl { kSwitch, kChoice, kSlider, kNumber, kText };

std::string_view to_string(VariableControl control);

// A row of VariablesPanel as it is drawn: what the control offers (E-T5 variable_built line). min, max and step are
// set for a slider and a number input only, choices for a choice only; a choice is its text as the list shows it.
struct BuiltVariable {
  std::string key;
  std::string name;
  VariableControl control = VariableControl::kText;
  std::optional<double> min;
  std::optional<double> max;
  std::optional<double> step;
  std::optional<std::vector<std::string>> choices;
  bool is_live = false;  // false when the row carries the "not live" tag
  std::string description;
};

// Who set the value a control shows (E-T5): the person, or the app (the module's value, or the value put back).
enum class ValueSetBy { kUser, kApp };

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

  // A row of VariablesPanel was built, or built again because its spec changed (E-T5).
  void log_variable_built(const BuiltVariable& variable);

  // The value a control of VariablesPanel shows changed (E-T5). value is what the control shows: a choice as its text.
  void log_variable_value(std::string_view key, std::string_view name, ValueSetBy by, const Json& value);

  // A row of VariablesPanel was removed: its variable is no longer in the module's spec (E-T5).
  void log_variable_removed(std::string_view key, std::string_view name);

 private:
  TestLog log_;
  std::map<ButtonPanel, std::vector<std::string>> last_buttons_;
  std::map<std::string, bool, std::less<>> last_banners_;
};

}  // namespace ondos::control_station
