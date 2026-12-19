#include "ondos/glove_controller/bt2_analysis.h"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "text_parsing.h"

namespace ondos::glove_controller::bt2 {
namespace {

constexpr int kMaxPatternId = 255;
constexpr int kMaxIntensityPct = 100;
constexpr int kMaxDurationMs = 65535;
constexpr std::array<std::string_view, 4> kRequiredColumns = {
    "pattern_id",
    "intensity_pct",
    "duration_ms",
    "vibration_enabled",
};

// Splits one CSV line supporting double-quoted fields and escaped quotes ("").
std::vector<std::string> parse_csv_row(std::string_view line) {
  std::vector<std::string> fields;
  std::string cell;
  bool in_quotes = false;
  for (std::size_t i = 0; i < line.size(); ++i) {
    const char ch = line[i];
    if (in_quotes) {
      if (ch == '"') {
        if ((i + 1) < line.size() && line[i + 1] == '"') {
          cell.push_back('"');
          ++i;
        } else {
          in_quotes = false;
        }
      } else {
        cell.push_back(ch);
      }
      continue;
    }
    if (ch == '"' && cell.empty()) {
      in_quotes = true;
    } else if (ch == ',') {
      fields.push_back(std::move(cell));
      cell.clear();
    } else {
      cell.push_back(ch);
    }
  }
  fields.push_back(std::move(cell));
  return fields;
}

bool parse_bool_cell(std::string_view value) {
  const std::string word = detail::to_lower_ascii(detail::trim_ascii(value));
  if (word == "1" || word == "true" || word == "yes") {
    return true;
  }
  if (word == "0" || word == "false" || word == "no") {
    return false;
  }
  throw std::invalid_argument("vibration_enabled must be 0 or 1, not '" + std::string(value) + "'");
}

std::int64_t parse_int_cell(std::string_view column, std::string_view value) {
  const auto parsed = detail::parse_int64(value);
  if (!parsed) {
    throw std::invalid_argument("invalid integer for " + std::string(column) + ": '" + std::string(value) + "'");
  }
  return *parsed;
}

std::string cell_at(const std::vector<std::string>& row, std::size_t column_index) {
  return column_index < row.size() ? row[column_index] : std::string{};
}

std::optional<std::int64_t> parse_case_marker_index(const LogEntry& entry) {
  if (entry.source != kSourcePc) {
    return std::nullopt;
  }
  const std::vector<std::string_view> fields = detail::split_char(entry.text, ',');
  if (fields.size() < 2 || fields[0] != kCaseMarker) {
    return std::nullopt;
  }
  return detail::parse_int64(fields[1]);
}

struct PatternAndTime {
  std::int64_t pattern_id = 0;
  std::uint32_t t_us = 0;
};

std::optional<PatternAndTime> parse_pattern_and_time(const std::vector<std::string_view>& fields) {
  if (fields.size() < 3) {
    return std::nullopt;
  }
  const auto pattern_id = detail::parse_int64(fields[1]);
  const auto t_us = detail::parse_int64(fields[2]);
  if (!pattern_id || !t_us) {
    return std::nullopt;
  }
  return PatternAndTime{*pattern_id, static_cast<std::uint32_t>(static_cast<std::uint64_t>(*t_us))};
}

}  // namespace

bool HapticCase::expects_motor() const {
  const bool is_known_pattern =
      std::find(kKnownPatternIds.begin(), kKnownPatternIds.end(), pattern_id) != kKnownPatternIds.end();
  return is_vibration_enabled && intensity_pct > 0 && is_known_pattern;
}

std::vector<HapticCase> parse_cases(std::string_view text) {
  std::vector<std::string> lines;
  detail::for_each_line(text, [&lines](std::string_view line) { lines.emplace_back(line); });

  std::unordered_map<std::string, std::size_t> header_index;
  if (!lines.empty()) {
    const std::vector<std::string> header = parse_csv_row(lines[0]);
    for (std::size_t i = 0; i < header.size(); ++i) {
      header_index.emplace(header[i], i);
    }
  }

  std::string missing_columns;
  for (const std::string_view column : kRequiredColumns) {
    if (header_index.find(std::string(column)) == header_index.end()) {
      if (!missing_columns.empty()) {
        missing_columns += ", ";
      }
      missing_columns += column;
    }
  }
  if (!missing_columns.empty()) {
    throw std::invalid_argument("haptic_cases.csv has no column " + missing_columns);
  }

  const std::size_t col_pattern = header_index.at("pattern_id");
  const std::size_t col_intensity = header_index.at("intensity_pct");
  const std::size_t col_duration = header_index.at("duration_ms");
  const std::size_t col_vibration = header_index.at("vibration_enabled");

  std::vector<HapticCase> cases;
  for (std::size_t i = 1; i < lines.size(); ++i) {
    if (lines[i].empty()) {
      continue;  // csv.DictReader skips completely blank lines
    }
    const std::size_t row_number = i + 1;
    const std::vector<std::string> row = parse_csv_row(lines[i]);
    std::int64_t pattern_id = 0;
    std::int64_t intensity_pct = 0;
    std::int64_t duration_ms = 0;
    bool is_vibration_enabled = false;
    try {
      pattern_id = parse_int_cell("pattern_id", cell_at(row, col_pattern));
      intensity_pct = parse_int_cell("intensity_pct", cell_at(row, col_intensity));
      duration_ms = parse_int_cell("duration_ms", cell_at(row, col_duration));
      is_vibration_enabled = parse_bool_cell(cell_at(row, col_vibration));
    } catch (const std::invalid_argument& error) {
      throw std::invalid_argument("haptic_cases.csv line " + std::to_string(row_number) + ": " + error.what());
    }

    if (pattern_id <= 0 || pattern_id > kMaxPatternId) {
      throw std::invalid_argument("haptic_cases.csv line " + std::to_string(row_number) + ": pattern_id " +
                                  std::to_string(pattern_id) +
                                  " is not for the platform (0 is the glove's own disconnected pattern)");
    }
    if (intensity_pct < 0 || intensity_pct > kMaxIntensityPct || duration_ms < 0 || duration_ms > kMaxDurationMs) {
      throw std::invalid_argument("haptic_cases.csv line " + std::to_string(row_number) +
                                  ": intensity_pct 0-100, duration_ms 0-65535");
    }
    cases.push_back(HapticCase{static_cast<int>(pattern_id), static_cast<int>(intensity_pct),
                               static_cast<int>(duration_ms), is_vibration_enabled});
  }
  return cases;
}

std::vector<CaseResult> analyse(const std::vector<HapticCase>& cases, const std::vector<LogEntry>& entries) {
  std::vector<CaseResult> results;
  results.reserve(cases.size());
  for (std::size_t index = 0; index < cases.size(); ++index) {
    CaseResult item;
    item.index = index;
    item.haptic_case = cases[index];
    results.push_back(std::move(item));
  }

  CaseResult* current = nullptr;
  std::unordered_map<std::int64_t, std::uint32_t> first_haptic_rx_us;

  for (const LogEntry& entry : entries) {
    const auto marker_index = parse_case_marker_index(entry);
    if (marker_index) {
      if (*marker_index >= 0 && static_cast<std::size_t>(*marker_index) < results.size()) {
        current = &results[static_cast<std::size_t>(*marker_index)];
      } else {
        current = nullptr;
      }
      first_haptic_rx_us.clear();
      continue;
    }

    if (current == nullptr || (entry.source != kSourceGlove && entry.source != kSourceReceiver)) {
      continue;
    }

    const std::vector<std::string_view> fields = detail::split_char(entry.text, ',');
    if (fields[0] == "err") {
      current->error_lines.push_back(entry.source + ": " + entry.text);
      continue;
    }
    if (entry.source != kSourceGlove) {
      continue;
    }

    const auto parsed = parse_pattern_and_time(fields);
    if (!parsed) {
      continue;
    }

    if (fields[0] == "haptic_rx" && parsed->pattern_id == current->haptic_case.pattern_id) {
      ++current->haptic_rx_count;
      first_haptic_rx_us.emplace(parsed->pattern_id, parsed->t_us);
    } else if (fields[0] == "motor_on") {
      ++current->motor_on_count;
      const auto rx_it = first_haptic_rx_us.find(parsed->pattern_id);
      if (rx_it != first_haptic_rx_us.end() && !current->delay_ms.has_value()) {
        const std::uint32_t delta_us = static_cast<std::uint32_t>(parsed->t_us - rx_it->second);
        current->delay_ms = static_cast<double>(delta_us) / kUsPerMs;
      }
    }
  }

  return results;
}

}  // namespace ondos::glove_controller::bt2
