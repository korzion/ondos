#include "app/plot.h"

#include <implot.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <limits>
#include <utility>

#include "app/theme.h"

namespace ondos::control_station {
namespace {

constexpr double kNoValue = std::numeric_limits<double>::quiet_NaN();
// A plot lower than this leaves out the time labels, so the values of its legend are not cut (review of #448).
constexpr float kMinHeightWithTimeLabels = 150.0F;
constexpr float kLineWidthPx = 2.5F;  // as the prototype on #327
constexpr ImPlotFlags kPlotFlags = ImPlotFlags_NoMenus | ImPlotFlags_NoBoxSelect;
constexpr char kNoValueText[] = "-";
// The text after it names the line, so the line keeps its id as the value changes.
constexpr char kLegendId[] = "###";
constexpr std::size_t kValueWidth = 7;   // "-123.4": the values of a legend line up
constexpr std::size_t kValueTextSize = 32;

// The line colours of the design (theme.h): the accent blue and orange, the two lines of a plot in the prototype on
// #327; then teal, violet and the two text colours. None is red (red is for the E-stop and faults only), and each is
// at least 3:1 against the plot area.
const std::array<ImVec4, 6> kSeriesColors{theme::kAccent,    theme::kPlotOrange, theme::kPlotTeal,
                                          theme::kPlotViolet, theme::kText,       theme::kTextMuted};

std::vector<PlotSeries>::iterator find_series(std::vector<PlotSeries>& series, std::string_view field) {
  return std::find_if(series.begin(), series.end(), [field](const PlotSeries& s) { return s.field == field; });
}

// One decimal, as the plots' units need it (mm, deg, Hz); "-0.0" is shown as "0.0".
std::string value_text(double value) {
  if (std::isnan(value)) {
    return kNoValueText;
  }
  std::array<char, kValueTextSize> text{};
  std::snprintf(text.data(), text.size(), "%.1f", value == 0.0 ? 0.0 : value);
  const std::string shown(text.data());
  return shown == "-0.0" ? "0.0" : shown;
}

std::string padded_left(const std::string& text, std::size_t width) {
  return text.size() < width ? std::string(width - text.size(), ' ') + text : text;
}

double value_of(const Json& msg, const std::string& field) {
  const auto value = msg.find(field);
  return value != msg.end() && value->is_number() ? value->get<double>() : kNoValue;
}

}  // namespace

Plot::Plot(std::string title, double window_s, DrawLog& draw_log)
    : title_(std::move(title)), window_s_(window_s), draw_log_(draw_log) {}

void Plot::add_field(std::string_view field) {
  if (find_series(data_.series, field) != data_.series.end()) {
    return;
  }
  // Samples that arrived before this field was added have no value for it.
  data_.series.push_back({std::string(field), std::vector<double>(data_.times_s.size(), kNoValue)});
  is_changed_ = true;
}

void Plot::remove_field(std::string_view field) {
  const auto series = find_series(data_.series, field);
  if (series == data_.series.end()) {
    return;
  }
  data_.series.erase(series);
  if (data_.series.empty()) {
    data_.times_s.clear();
  }
  is_changed_ = true;
}

void Plot::add_message(const Json& msg, double t_recv_s) {
  if (data_.series.empty()) {
    return;
  }
  data_.times_s.push_back(t_recv_s);
  for (PlotSeries& series : data_.series) {
    series.values.push_back(value_of(msg, series.field));
  }
  drop_samples_before(t_recv_s - window_s_);
  is_changed_ = true;
}

void Plot::renew() {
  if (!is_changed_) {
    return;
  }
  shown_ = data_;
  is_changed_ = false;
  is_renewal_logged_ = false;
}

void Plot::clear() {
  data_.times_s.clear();
  for (PlotSeries& series : data_.series) {
    series.values.clear();
  }
  is_changed_ = true;
}

void Plot::draw(ImVec2 size) {
  const theme::FontScope font(theme::fonts().mono, theme::kPlotTextSize);  // as the prototype's plots
  ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0F);                 // ImPlot draws its own border
  const bool is_visible = ImPlot::BeginPlot(title_.c_str(), size, kPlotFlags);
  ImGui::PopStyleVar();
  if (!is_visible) {
    return;  // scrolled out of view: not drawn, so not in the draw log either
  }
  set_up_axes(size.y >= theme::scaled(kMinHeightWithTimeLabels));
  const std::vector<std::string> labels = legend();
  for (std::size_t i = 0; i < shown_.series.size(); ++i) {
    const PlotSeries& series = shown_.series[i];
    ImPlotSpec spec;
    spec.LineColor = kSeriesColors[i % kSeriesColors.size()];
    spec.LineWeight = theme::scaled(kLineWidthPx);
    const std::string label = labels[i] + kLegendId + series.field;
    ImPlot::PlotLine(label.c_str(), shown_.times_s.data(), series.values.data(),
                     static_cast<int>(shown_.times_s.size()), spec);
  }
  log_draw();
  ImPlot::EndPlot();
}

const std::string& Plot::title() const { return title_; }

bool Plot::has_fields() const { return !data_.series.empty(); }

const PlotData& Plot::shown() const { return shown_; }

std::vector<std::string> Plot::legend() const {
  std::vector<std::string> legend;
  legend.reserve(shown_.series.size());
  for (const PlotSeries& series : shown_.series) {
    const double newest = series.values.empty() ? kNoValue : series.values.back();
    // The value first: a narrow plot cuts the end of a legend line (review of #448).
    legend.push_back(padded_left(value_text(newest), kValueWidth) + " " + series.field);
  }
  return legend;
}

void Plot::drop_samples_before(double cutoff_s) {
  const auto first_kept = std::find_if(data_.times_s.begin(), data_.times_s.end(),
                                       [cutoff_s](double time_s) { return time_s >= cutoff_s; });
  const auto old_count = first_kept - data_.times_s.begin();
  data_.times_s.erase(data_.times_s.begin(), first_kept);
  for (PlotSeries& series : data_.series) {
    series.values.erase(series.values.begin(), series.values.begin() + old_count);
  }
}

void Plot::set_up_axes(bool has_time_labels) const {
  const bool is_empty = shown_.times_s.empty();
  ImPlot::SetupAxes(nullptr, nullptr, is_empty || !has_time_labels ? ImPlotAxisFlags_NoTickLabels : ImPlotAxisFlags_None,
                    ImPlotAxisFlags_AutoFit);
  ImPlot::SetupLegend(ImPlotLocation_NorthWest);
  if (is_empty) {
    return;
  }
  // The right edge is the newest sample, not the clock, so the time axis stops when the data stops.
  const double newest_s = shown_.times_s.back();
  ImPlot::SetupAxisScale(ImAxis_X1, ImPlotScale_Time);
  ImPlot::SetupAxisLimits(ImAxis_X1, newest_s - window_s_, newest_s, ImPlotCond_Always);
}

// One line per renewal. It reads the axis back from ImPlot, so a wrong axis shows in the log (E-T1).
void Plot::log_draw() {
  if (is_renewal_logged_ || shown_.times_s.empty()) {
    return;
  }
  is_renewal_logged_ = true;
  const ImPlotRange axis = ImPlot::GetPlotLimits().X;
  draw_log_.log_draw({title_, axis.Min, axis.Max, shown_.times_s.front(), shown_.times_s.size()});
}

}  // namespace ondos::control_station
