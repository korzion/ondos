// Joins serial read chunks into complete newline-terminated lines (port of glove-controller/tools/line_joiner.py, #296).
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace ondos::glove_controller {

class LineJoiner {
 public:
  // Appends one piece (as from serial readline() on a timeout). Returns the complete line including its trailing '\n'
  // when the accumulated buffer ends with '\n', otherwise std::nullopt.
  std::optional<std::string> add(std::string_view piece);

  // Appends an arbitrary chunk of serial bytes (which may contain zero, one, or multiple '\n' characters) and returns
  // every complete '\n'-terminated line in order. Any trailing incomplete bytes remain buffered for the next call.
  std::vector<std::string> add_bytes(std::string_view chunk);

  // Drops any unfinished partial line currently buffered.
  void clear();

 private:
  std::string pending_;
};

// Decodes bytes as UTF-8, replacing invalid byte sequences with U+FFFD (matching Python's errors="replace").
std::string decode_utf8_replace(std::string_view raw);

}  // namespace ondos::glove_controller
