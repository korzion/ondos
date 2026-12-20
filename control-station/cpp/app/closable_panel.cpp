#include "app/closable_panel.h"

namespace ondos::control_station {

void report_open_changes(std::vector<ClosablePanel>& panels) {
  for (ClosablePanel& panel : panels) {
    if (panel.is_open == panel.was_open) {
      continue;
    }
    panel.was_open = panel.is_open;
    const std::function<void()>& hook = panel.is_open ? panel.on_open : panel.on_close;
    if (hook) {
      hook();
    }
  }
}

void open_default_panels(std::vector<ClosablePanel>& panels) {
  for (ClosablePanel& panel : panels) {
    panel.is_open = panel.is_open_by_default;
  }
}

}  // namespace ondos::control_station
