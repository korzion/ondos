#include "SerialLineReader.h"

namespace ondos {

void SerialLineReader::clearIfFinished() {
  if (is_finished_) {
    length_ = 0;
    line_[0] = '\0';
    is_overflow_ = false;
    is_finished_ = false;
  }
}

bool SerialLineReader::feed(char c) {
  clearIfFinished();
  if (c == '\r') {
    return false;
  }
  if (c == '\n') {
    line_[length_] = '\0';
    is_finished_ = true;
    return true;
  }
  if (length_ >= MAX_LINE_LENGTH) {
    is_overflow_ = true;  // keep reading to the end of the line, but store nothing more
    return false;
  }
  line_[length_++] = c;
  return false;
}

}  // namespace ondos
