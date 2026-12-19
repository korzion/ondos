#include "ondos/glove_controller/bt3_analysis.h"

#include <algorithm>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "text_parsing.h"

namespace ondos::glove_controller::bt3 {
namespace {

bool is_disconnected_pattern(std::string_view text) {
  const std::vector<std::string_view> fields = detail::split_char(text, ',');
  return fields.size() >= 2 && fields[0] == "motor_on" && fields[1] == kDisconnectedPatternId;
}

// Longest interval without an rx line between off_t_s and end_t_s (boundaries included).
std::optional<double> compute_max_gap_s(double off_t_s, std::vector<double> rx_times_s, double end_t_s) {
  if (rx_times_s.empty()) {
    return std::nullopt;
  }
  std::sort(rx_times_s.begin(), rx_times_s.end());

  std::vector<double> points;
  points.reserve(rx_times_s.size() + 2);
  points.push_back(off_t_s);
  points.insert(points.end(), rx_times_s.begin(), rx_times_s.end());
  points.push_back(end_t_s);

  double max_gap = points[1] - points[0];
  for (std::size_t i = 1; (i + 1) < points.size(); ++i) {
    max_gap = std::max(max_gap, points[i + 1] - points[i]);
  }
  return max_gap;
}

double max_entry_time_s(const std::vector<LogEntry>& entries, double fallback_t_s) {
  if (entries.empty()) {
    return fallback_t_s;
  }
  double max_t = entries.front().t_s;
  for (std::size_t i = 1; i < entries.size(); ++i) {
    max_t = std::max(max_t, entries[i].t_s);
  }
  return max_t;
}

}  // namespace

DisconnectResult analyse(const std::vector<LogEntry>& entries) {
  DisconnectResult result;

  const LogEntry* off_entry = nullptr;
  for (const LogEntry& entry : entries) {
    if ((entry.source == kSourceGlove || entry.source == kSourceReceiver) && detail::starts_with(entry.text, "err,")) {
      result.errors.push_back(entry.source + ": " + entry.text);
    }
    if (off_entry == nullptr && entry.source == kSourcePc && entry.text == kCommandGameinfoOff) {
      off_entry = &entry;
    }
  }

  if (off_entry == nullptr) {
    return result;
  }

  result.has_gameinfo_off = true;
  result.off_t_s = off_entry->t_s;

  std::optional<double> pattern_t_s;
  std::vector<double> rx_times_s;

  for (const LogEntry& entry : entries) {
    if (entry.source == kSourceReceiver && detail::starts_with(entry.text, "rx,") && entry.t_s >= off_entry->t_s) {
      rx_times_s.push_back(entry.t_s);
    } else if (entry.source == kSourceReceiver && detail::starts_with(entry.text, "ok,gameinfo_off")) {
      if (entry.t_s >= off_entry->t_s) {
        result.has_ok_for_off = true;
      }
    } else if (entry.source == kSourceGlove && is_disconnected_pattern(entry.text)) {
      if (entry.t_s >= (off_entry->t_s - kQuietBeforeOffS) && entry.t_s < off_entry->t_s) {
        result.is_pattern_played_before_off = true;
      } else if (entry.t_s >= off_entry->t_s && !pattern_t_s.has_value()) {
        pattern_t_s = entry.t_s;
      }
    }
  }

  const double end_t_s = max_entry_time_s(entries, off_entry->t_s);

  if (pattern_t_s.has_value()) {
    result.pattern_delay_s = *pattern_t_s - off_entry->t_s;
    result.rx_after_pattern_count = static_cast<std::size_t>(
        std::count_if(rx_times_s.begin(), rx_times_s.end(), [t = *pattern_t_s](double rx_t) { return rx_t >= t; }));
    result.time_after_pattern_s = end_t_s - *pattern_t_s;
  }

  result.max_gap_s = compute_max_gap_s(off_entry->t_s, std::move(rx_times_s), end_t_s);
  return result;
}

}  // namespace ondos::glove_controller::bt3
