#include "ondos/glove_controller/line_joiner.h"

#include <cstddef>
#include <cstdint>

namespace ondos::glove_controller {
namespace {

constexpr std::string_view kReplacementChar = "\xEF\xBF\xBD";

bool is_continuation(std::uint8_t byte) { return (byte & 0xC0U) == 0x80U; }

// Returns the valid UTF-8 sequence length starting at data[i], or 0 if invalid.
std::size_t valid_utf8_length(std::string_view raw, std::size_t i) {
  const auto b0 = static_cast<std::uint8_t>(raw[i]);
  if (b0 <= 0x7FU) {
    return 1;
  }
  if (b0 >= 0xC2U && b0 <= 0xDFU) {
    if (i + 1 < raw.size() && is_continuation(static_cast<std::uint8_t>(raw[i + 1]))) {
      return 2;
    }
    return 0;
  }
  if (b0 >= 0xE0U && b0 <= 0xEFU) {
    if (i + 2 < raw.size()) {
      const auto b1 = static_cast<std::uint8_t>(raw[i + 1]);
      const auto b2 = static_cast<std::uint8_t>(raw[i + 2]);
      const bool valid_b1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                            : (b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                            : is_continuation(b1);
      if (valid_b1 && is_continuation(b2)) {
        return 3;
      }
    }
    return 0;
  }
  if (b0 >= 0xF0U && b0 <= 0xF4U) {
    if (i + 3 < raw.size()) {
      const auto b1 = static_cast<std::uint8_t>(raw[i + 1]);
      const auto b2 = static_cast<std::uint8_t>(raw[i + 2]);
      const auto b3 = static_cast<std::uint8_t>(raw[i + 3]);
      const bool valid_b1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                            : (b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                            : is_continuation(b1);
      if (valid_b1 && is_continuation(b2) && is_continuation(b3)) {
        return 4;
      }
    }
    return 0;
  }
  return 0;
}

// Length of a maximal ill-formed UTF-8 subpart starting at raw[i] (W3C / Python errors="replace" rule).
std::size_t invalid_subpart_length(std::string_view raw, std::size_t i) {
  const auto b0 = static_cast<std::uint8_t>(raw[i]);
  if (b0 >= 0xE0U && b0 <= 0xEFU && i + 1 < raw.size()) {
    const auto b1 = static_cast<std::uint8_t>(raw[i + 1]);
    const bool valid_b1 = (b0 == 0xE0U) ? (b1 >= 0xA0U && b1 <= 0xBFU)
                          : (b0 == 0xEDU) ? (b1 >= 0x80U && b1 <= 0x9FU)
                                          : is_continuation(b1);
    return valid_b1 ? 2 : 1;
  }
  if (b0 >= 0xF0U && b0 <= 0xF4U && i + 1 < raw.size()) {
    const auto b1 = static_cast<std::uint8_t>(raw[i + 1]);
    const bool valid_b1 = (b0 == 0xF0U) ? (b1 >= 0x90U && b1 <= 0xBFU)
                          : (b0 == 0xF4U) ? (b1 >= 0x80U && b1 <= 0x8FU)
                                          : is_continuation(b1);
    if (!valid_b1) {
      return 1;
    }
    if (i + 2 < raw.size() && is_continuation(static_cast<std::uint8_t>(raw[i + 2]))) {
      return 3;
    }
    return 2;
  }
  return 1;
}

}  // namespace

std::optional<std::string> LineJoiner::add(std::string_view piece) {
  pending_.append(piece);
  if (pending_.empty() || pending_.back() != '\n') {
    return std::nullopt;
  }
  std::string line = std::move(pending_);
  pending_.clear();
  return line;
}

std::vector<std::string> LineJoiner::add_bytes(std::string_view chunk) {
  pending_.append(chunk);
  std::vector<std::string> lines;
  std::size_t start = 0;
  while (true) {
    const std::size_t newline = pending_.find('\n', start);
    if (newline == std::string::npos) {
      break;
    }
    lines.push_back(pending_.substr(start, newline - start + 1));
    start = newline + 1;
  }
  if (start > 0) {
    pending_.erase(0, start);
  }
  return lines;
}

void LineJoiner::clear() { pending_.clear(); }

std::string decode_utf8_replace(std::string_view raw) {
  std::string out;
  out.reserve(raw.size());
  std::size_t i = 0;
  while (i < raw.size()) {
    const std::size_t len = valid_utf8_length(raw, i);
    if (len > 0) {
      out.append(raw.substr(i, len));
      i += len;
    } else {
      out.append(kReplacementChar);
      i += invalid_subpart_length(raw, i);
    }
  }
  return out;
}

}  // namespace ondos::glove_controller
