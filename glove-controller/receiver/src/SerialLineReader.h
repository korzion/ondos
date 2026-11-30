#pragma once
#include <cstddef>

namespace ondos {

// Collects serial characters into lines (ended by '\n'; '\r' is ignored). For a line that is longer than the
// buffer, isOverflow() is true when the line ends and line() holds only its first part: the caller drops it.
class SerialLineReader {
 public:
  static constexpr size_t MAX_LINE_LENGTH = 63;

  // Feed one character; true when a line has ended (read it with line() before the next feed()).
  bool feed(char c);

  const char* line() const { return line_; }
  bool isOverflow() const { return is_overflow_; }

 private:
  void clearIfFinished();

  char line_[MAX_LINE_LENGTH + 1] = {};
  size_t length_ = 0;
  bool is_overflow_ = false;
  bool is_finished_ = false;
};

}  // namespace ondos
