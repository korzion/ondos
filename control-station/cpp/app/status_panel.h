// StatusPanel (E.5): Vision, glove and AI status, and vision/edit_state with its reason. The TypeScript StatusPanel
// (control-station/src/renderer/statusPanel.ts) is the specification; the icon in front of every line is Arif's
// design on #327.
#pragma once

#include <array>
#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "app/widgets.h"
#include "ondos/bus.h"
#include "ondos/json.h"

namespace ondos::control_station {

class StatusPanel {
 public:
  // Subscribes to vision/status, glove/state, ai/status and vision/edit_state; replayed messages are shown with
  // "(replay)". Every line starts as missing.
  explicit StatusPanel(Bus& bus);
  ~StatusPanel();
  StatusPanel(const StatusPanel&) = delete;
  StatusPanel& operator=(const StatusPanel&) = delete;
  StatusPanel(StatusPanel&&) = delete;
  StatusPanel& operator=(StatusPanel&&) = delete;

  // ---- E.5 methods. Both ignore topics the panel does not show.
  void on_status(std::string_view topic, const Json& msg);
  // Called by TopicHealthMonitor (#330). The next message of the topic ends the missing state.
  void set_missing(std::string_view topic);

  // Not in the E.5 table (rule 9, noted on #327): every panel of the ImGui app draws itself once per frame.
  void draw() const;

  // A line as shown; empty while it is hidden (ai/status while missing).
  [[nodiscard]] std::string line(std::string_view topic) const;
  [[nodiscard]] bool is_missing(std::string_view topic) const;
  // The icon of a line (#327): a missing line is a fault.
  [[nodiscard]] StatusLevel level(std::string_view topic) const;

  static constexpr std::size_t kLineCount = 4;

 private:
  struct StatusLine {
    std::string_view topic;
    std::string text;
    bool is_missing = true;
    bool is_hidden = false;
    StatusLevel level = StatusLevel::kFault;
  };

  [[nodiscard]] const StatusLine* find_line(std::string_view topic) const;
  StatusLine* find_line(std::string_view topic);

  Bus& bus_;
  std::array<StatusLine, kLineCount> lines_;
  std::vector<SubscriptionId> subscriptions_;
};

}  // namespace ondos::control_station
