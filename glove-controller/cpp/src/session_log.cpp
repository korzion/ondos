#include "ondos/glove_controller/session_log.h"

#include <algorithm>
#include <array>
#include <optional>

#include "ondos/glove_controller/number_text.h"
#include "text_parsing.h"

namespace ondos::glove_controller {
namespace {

constexpr int kTimeDecimals = 4;
constexpr std::array<std::string_view, 3> kSources = {kSourceGlove, kSourceReceiver, kSourcePc};

// The three fields of a line: split at the first two separators, as Python's split(FIELD_SEPARATOR, 2).
struct Fields {
  std::string_view time;
  std::string_view source;
  std::string_view text;
};

std::optional<Fields> fields_of(std::string_view line) {
  const auto first = line.find(kFieldSeparator);
  if (first == std::string_view::npos) {
    return std::nullopt;
  }
  const auto second = line.find(kFieldSeparator, first + 1);
  if (second == std::string_view::npos) {
    return std::nullopt;
  }
  return Fields{line.substr(0, first), line.substr(first + 1, second - first - 1), line.substr(second + 1)};
}

bool is_source(std::string_view source) {
  return std::find(kSources.begin(), kSources.end(), source) != kSources.end();
}

}  // namespace

std::string format_entry(const LogEntry& entry) {
  return fixed_text(entry.t_s, kTimeDecimals) + kFieldSeparator + entry.source + kFieldSeparator + entry.text;
}

std::vector<LogEntry> parse_log(std::string_view text) {
  std::vector<LogEntry> entries;
  detail::for_each_line(text, [&entries](std::string_view line) {
    const auto fields = fields_of(line);
    if (!fields || !is_source(fields->source)) {
      return;
    }
    const auto t_s = detail::parse_double(fields->time);
    if (!t_s) {
      return;
    }
    entries.push_back(LogEntry{*t_s, std::string(fields->source), std::string(detail::trim_ascii(fields->text))});
  });
  std::stable_sort(entries.begin(), entries.end(),
                   [](const LogEntry& lhs, const LogEntry& rhs) { return lhs.t_s < rhs.t_s; });
  return entries;
}

SourceTexts split_by_source(std::string_view text) {
  SourceTexts texts;
  detail::for_each_line(text, [&texts](std::string_view line) {
    const auto fields = fields_of(line);
    if (!fields) {
      return;
    }
    if (fields->source == kSourceGlove) {
      texts.glove.emplace_back(fields->text);
    } else if (fields->source == kSourceReceiver) {
      texts.receiver.emplace_back(fields->text);
    }
  });
  return texts;
}

}  // namespace ondos::glove_controller
