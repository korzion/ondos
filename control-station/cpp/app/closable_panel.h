// A panel of the page (E.5 "every panel can be shown or hidden"): an ImGui window in the dockspace that the View menu
// and the window's own close button open and close. The Tab base class of the TypeScript app is gone (PORTING.md
// section 9); a panel is a list entry instead.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ondos::control_station {

struct ClosablePanel {
  std::string title;  // window title, View menu entry and dock layout name
  bool is_open_by_default = true;
  bool is_open = false;   // set by the View menu, the window's close button and Reset layout
  bool was_open = false;  // is_open as report_open_changes() last saw it
  std::function<void()> draw;                             // inside the panel's window
  std::function<std::vector<std::string>()> controls;    // for the UI log's layout line (E-T16)
  std::function<void()> on_open;                          // may be empty
  std::function<void()> on_close;                         // may be empty
  std::function<void()> on_hidden;  // open but not shown in this frame (behind another tab, collapsed); may be empty
};

// Calls on_open or on_close of every panel whose is_open changed since the last call. Called once per frame, so it
// covers every way a panel opens or closes.
void report_open_changes(std::vector<ClosablePanel>& panels);

// Every panel back to is_open_by_default (Reset layout).
void open_default_panels(std::vector<ClosablePanel>& panels);

}  // namespace ondos::control_station
