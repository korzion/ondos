// PlotsPanel (E.5, E-R1): one Plot per topic and unit, so that fields with different units (ball position and speed) do
// not squeeze each other. The TypeScript PlotsTab (control-station/src/renderer/plotsTab.ts) is the specification.
#pragma once

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "app/draw_log.h"
#include "app/plot.h"
#include "app/redraw_timer.h"
#include "ondos/bus.h"
#include "ondos/json.h"

namespace ondos::control_station {

class PlotsPanel {
 public:
  // Adds the fields shown at start and subscribes to their topics for the whole life of the app, so the last
  // plot_window_s are there when the panel opens. Replayed messages are plotted like live ones.
  PlotsPanel(Bus& bus, DrawLog draw_log);
  ~PlotsPanel();
  PlotsPanel(const PlotsPanel&) = delete;
  PlotsPanel& operator=(const PlotsPanel&) = delete;
  PlotsPanel(PlotsPanel&&) = delete;
  PlotsPanel& operator=(PlotsPanel&&) = delete;

  // ---- E.5 methods
  void add_field(std::string_view topic, std::string_view field);
  void remove_field(std::string_view topic, std::string_view field);
  void on_message(std::string_view topic, const Json& msg, double t_recv_s);
  void draw();

  // Not in the E.5 table (rule 9, noted on #328): the charts in the order the panel shows them.
  [[nodiscard]] std::vector<const Plot*> plots() const;
  // Empties every chart, so that one line never joins two positions of a replay.
  void clear();

 private:
  struct TopicPlot {
    std::string topic;
    std::string unit;
    std::unique_ptr<Plot> plot;  // a stable address while the list changes
  };

  std::vector<TopicPlot>::iterator find_plot(std::string_view topic, std::string_view unit);
  [[nodiscard]] bool has_plot_of(std::string_view topic) const;
  // The broker sends a retained message again after a reconnect, and the Bus lets it through.
  bool is_repeat(std::string_view topic, const Json& msg);
  // False for a retained message that says nothing about now: its writer is offline, or the message is too old.
  [[nodiscard]] bool is_current(std::string_view topic, const Json& msg) const;

  Bus& bus_;
  DrawLog draw_log_;
  double window_s_;
  RedrawTimer redraw_timer_;
  std::vector<TopicPlot> plots_;
  std::map<std::string, bool, std::less<>> is_online_;  // by program, from sys/online/<program>
  std::map<std::string, Json, std::less<>> last_retained_;  // by topic
  SubscriptionId online_subscription_;
  std::map<std::string, SubscriptionId, std::less<>> topic_subscriptions_;
};

// The unit in the name of a field (D4), e.g. "mm/s" for vx_mm_s and "deg/mm" for pid_kp_deg_per_mm; empty without one.
std::string unit_of(std::string_view field);

}  // namespace ondos::control_station
