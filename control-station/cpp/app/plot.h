// One chart (E.5 "Plot"): keeps the time and value data of its fields, drops what is older than the plot window and
// draws it with ImPlot. The TypeScript Plot (control-station/src/renderer/plot.ts) is the specification.
#pragma once

#include <imgui.h>

#include <string>
#include <string_view>
#include <vector>

#include "app/draw_log.h"
#include "ondos/json.h"

namespace ondos::control_station {

struct PlotSeries {
  std::string field;
  std::vector<double> values;  // one per time; NaN where the message had no number, which leaves a gap in the line
};

struct PlotData {
  std::vector<double> times_s;
  std::vector<PlotSeries> series;
};

class Plot {
 public:
  // title is shown above the chart and names it in the draw log (E-T1). draw_log must outlive the plot.
  Plot(std::string title, double window_s, DrawLog& draw_log);

  // ---- E.5 methods
  void add_field(std::string_view field);
  void remove_field(std::string_view field);
  void add_message(const Json& msg, double t_recv_s);
  // Draws what the last renew() took over; called in every frame, as ImGui needs it.
  void draw(ImVec2 size);

  // ---- Not in the E.5 table (rule 9, noted on #328)
  // Takes over what changed since the last call: new samples, or a field added or removed. PlotsPanel calls it at
  // plot_rate_hz. Without a change the chart stays as it is, so its time axis stops when the source stops (E.8).
  void renew();
  // Drops the samples and keeps the fields.
  void clear();
  [[nodiscard]] const std::string& title() const;
  [[nodiscard]] bool has_fields() const;
  // What draw() shows.
  [[nodiscard]] const PlotData& shown() const;
  // The legend: per line its field and its newest shown value, so the operator reads the live value without the
  // mouse (Arif, December 2026). "-" when the newest sample has no number.
  [[nodiscard]] std::vector<std::string> legend() const;

 private:
  void drop_samples_before(double cutoff_s);
  void set_up_axes(bool has_time_labels) const;
  void log_draw();

  std::string title_;
  double window_s_;
  DrawLog& draw_log_;
  PlotData data_;
  PlotData shown_;
  bool is_changed_ = false;
  bool is_renewal_logged_ = true;
};

}  // namespace ondos::control_station
