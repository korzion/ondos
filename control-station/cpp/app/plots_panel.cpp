#include "app/plots_panel.h"

#include <imgui.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <functional>
#include <utility>

#include "app/theme.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"
#include "ondos/variable_rules.h"

namespace ondos::control_station {
namespace {

// The charts stand in two columns and share the height of the panel, so that all of them are drawn at once (E-T1).
constexpr std::size_t kColumnCount = 2;
constexpr ImVec2 kMinPlotSize{120.0F, 100.0F};  // a smaller panel scrolls

// E.8: no vision/status for 3 s means that Vision has stopped. Other retained topics use the plot window.
constexpr double kVisionStatusMaxAgeS = 3.0;

struct PlotField {
  std::string_view topic;
  std::string_view field;
};
// Shown at start: ball position and speed, tilt, hand tilt, PID tilt and fps (C.9, E.8). Only added fields are stored.
constexpr std::array<PlotField, 11> kDefaultFields{{{topics::kVisionBall, "x_mm"},
                                                   {topics::kVisionBall, "y_mm"},
                                                   {topics::kVisionBall, "vx_mm_s"},
                                                   {topics::kVisionBall, "vy_mm_s"},
                                                   {topics::kPlatformState, "tilt_x_deg"},
                                                   {topics::kPlatformState, "tilt_y_deg"},
                                                   {topics::kGloveState, "hand_tilt_x_deg"},
                                                   {topics::kGloveState, "hand_tilt_y_deg"},
                                                   {topics::kControlTargetTilt, "target_tilt_x_deg"},
                                                   {topics::kControlTargetTilt, "target_tilt_y_deg"},
                                                   {topics::kVisionStatus, "fps_hz"}}};

struct UnitSuffix {
  std::string_view suffix;
  std::string_view unit;
};
// The unit suffixes of D4. "_mm_s" and "_deg_s" come before "_s", so that a speed is not read as seconds.
constexpr std::array<UnitSuffix, 12> kUnitSuffixes{{{"_mm_s", "mm/s"},
                                                   {"_deg_s", "deg/s"},
                                                   {"_m_s2", "m/s\xC2\xB2"},  // UTF-8 for a raised 2
                                                   {"_mm", "mm"},
                                                   {"_deg", "deg"},
                                                   {"_ms", "ms"},
                                                   {"_s", "s"},
                                                   {"_hz", "Hz"},
                                                   {"_pct", "%"},
                                                   {"_dbm", "dBm"},
                                                   {"_v", "V"},
                                                   {"_cells", "cells"}}};
// D4: a compound unit divides with _per_ (pid_kp_deg_per_mm = deg/mm).
constexpr std::string_view kPerSuffix = "_per";

bool ends_with(std::string_view text, std::string_view suffix) {
  return text.size() >= suffix.size() && text.substr(text.size() - suffix.size()) == suffix;
}

std::string plot_title(std::string_view topic, const std::string& unit) {
  return unit.empty() ? std::string(topic) : std::string(topic) + " (" + unit + ")";
}

// The default until VariablesPanel (#329) gives the values of the cs key.
double app_variable(const char* name) { return default_variables("cs").at(name).get<double>(); }

}  // namespace

std::string unit_of(std::string_view field) {
  const auto match = std::find_if(kUnitSuffixes.begin(), kUnitSuffixes.end(),
                                  [field](const UnitSuffix& unit) { return ends_with(field, unit.suffix); });
  if (match == kUnitSuffixes.end()) {
    return {};
  }
  const std::string unit(match->unit);
  const std::string_view rest = field.substr(0, field.size() - match->suffix.size());
  if (!ends_with(rest, kPerSuffix)) {
    return unit;
  }
  const std::string numerator = unit_of(rest.substr(0, rest.size() - kPerSuffix.size()));
  if (numerator.empty()) {
    return {};
  }
  const bool is_divided = unit.find('/') != std::string::npos;
  return numerator + "/" + (is_divided ? "(" + unit + ")" : unit);
}

PlotsPanel::PlotsPanel(Bus& bus, DrawLog draw_log)
    : bus_(bus),
      draw_log_(std::move(draw_log)),
      window_s_(app_variable("plot_window_s")),
      redraw_timer_(app_variable("plot_rate_hz")),
      online_subscription_(bus.subscribe(
          std::string(topics::kSysOnlineAll),
          [this](const ReceivedMessage& received) {
            const std::string program = received.topic.substr(received.topic.rfind('/') + 1);
            is_online_[program] = received.message.is_boolean() && received.message.get<bool>();
          },
          ReplayMessages::Accept)) {
  for (const PlotField& plot_field : kDefaultFields) {
    add_field(plot_field.topic, plot_field.field);
  }
}

PlotsPanel::~PlotsPanel() {
  bus_.unsubscribe(online_subscription_);
  for (const auto& topic_subscription : topic_subscriptions_) {
    bus_.unsubscribe(topic_subscription.second);
  }
}

void PlotsPanel::add_field(std::string_view topic, std::string_view field) {
  const std::string unit = unit_of(field);
  auto topic_plot = find_plot(topic, unit);
  if (topic_plot == plots_.end()) {
    plots_.push_back({std::string(topic), unit, std::make_unique<Plot>(plot_title(topic, unit), window_s_, draw_log_)});
    topic_plot = std::prev(plots_.end());
  }
  topic_plot->plot->add_field(field);
  if (topic_subscriptions_.find(topic) == topic_subscriptions_.end()) {
    const SubscriptionId subscription = bus_.subscribe(
        std::string(topic),
        [this](const ReceivedMessage& received) { on_message(received.topic, received.message, received.t_recv_s); },
        ReplayMessages::Accept);
    topic_subscriptions_.emplace(topic, subscription);
  }
}

void PlotsPanel::remove_field(std::string_view topic, std::string_view field) {
  const auto topic_plot = find_plot(topic, unit_of(field));
  if (topic_plot == plots_.end()) {
    return;
  }
  topic_plot->plot->remove_field(field);
  if (topic_plot->plot->has_fields()) {
    return;
  }
  plots_.erase(topic_plot);
  const auto subscription = topic_subscriptions_.find(topic);
  if (!has_plot_of(topic) && subscription != topic_subscriptions_.end()) {
    bus_.unsubscribe(subscription->second);
    topic_subscriptions_.erase(subscription);
  }
}

void PlotsPanel::on_message(std::string_view topic, const Json& msg, double t_recv_s) {
  const TopicInfo* info = find_topic(topic);
  const bool is_retained_topic = info != nullptr && info->retained;
  if (is_retained_topic && (is_repeat(topic, msg) || !is_current(topic, msg))) {
    return;
  }
  for (const TopicPlot& topic_plot : plots_) {
    if (topic_plot.topic == topic) {
      topic_plot.plot->add_message(msg, t_recv_s);
    }
  }
}

void PlotsPanel::draw() {
  if (plots_.empty()) {
    return;
  }
  const bool is_renewal_due = redraw_timer_.is_due(now_s());
  const ImVec2 spacing = ImGui::GetStyle().ItemSpacing;
  const ImVec2 available = ImGui::GetContentRegionAvail();
  const auto columns = static_cast<float>(kColumnCount);
  const auto rows = static_cast<float>((plots_.size() + kColumnCount - 1) / kColumnCount);
  const ImVec2 size{std::max(theme::scaled(kMinPlotSize).x, (available.x - spacing.x * (columns - 1.0F)) / columns),
                    std::max(theme::scaled(kMinPlotSize).y, (available.y - spacing.y * (rows - 1.0F)) / rows)};
  for (std::size_t i = 0; i < plots_.size(); ++i) {
    if (i % kColumnCount != 0) {
      ImGui::SameLine();
    }
    if (is_renewal_due) {
      plots_[i].plot->renew();
    }
    plots_[i].plot->draw(size);
  }
}

std::vector<const Plot*> PlotsPanel::plots() const {
  std::vector<const Plot*> plots;
  for (const TopicPlot& topic_plot : plots_) {
    plots.push_back(topic_plot.plot.get());
  }
  return plots;
}

void PlotsPanel::clear() {
  for (const TopicPlot& topic_plot : plots_) {
    topic_plot.plot->clear();
  }
}

std::vector<PlotsPanel::TopicPlot>::iterator PlotsPanel::find_plot(std::string_view topic, std::string_view unit) {
  return std::find_if(plots_.begin(), plots_.end(), [topic, unit](const TopicPlot& topic_plot) {
    return topic_plot.topic == topic && topic_plot.unit == unit;
  });
}

bool PlotsPanel::has_plot_of(std::string_view topic) const {
  return std::any_of(plots_.begin(), plots_.end(),
                     [topic](const TopicPlot& topic_plot) { return topic_plot.topic == topic; });
}

bool PlotsPanel::is_repeat(std::string_view topic, const Json& msg) {
  Json& last = last_retained_[std::string(topic)];
  if (last == msg) {
    return true;
  }
  last = msg;
  return false;
}

// IF-03: the broker hands out a retained message also long after its writer stopped. It is plotted only while its
// writer is online and while it is fresh, so that the plot freezes when the writer stops (E.8). Replay passes the same
// checks: its writer is replay, online while it plays.
bool PlotsPanel::is_current(std::string_view topic, const Json& msg) const {
  const auto is_online = is_online_.find(msg.at("writer").get<std::string>());
  if (is_online == is_online_.end() || !is_online->second) {
    return false;
  }
  const double max_age_s = topic == topics::kVisionStatus ? kVisionStatusMaxAgeS : window_s_;
  return now_s() - msg.at("timestamp_s").get<double>() <= max_age_s;
}

}  // namespace ondos::control_station
