// The text of IF-09 lines, shared by the reader (recording.cpp) and the writer (recording_writer.cpp).
// Internal to shared/cpp: modules use ondos/recording.h and ondos/recording_writer.h.
#pragma once

#include <string>

#include "ondos/recording.h"

namespace ondos::detail {

// IF-09: one file per game, named <game_id>.jsonl.
inline constexpr char kRecordingFileExtension[] = ".jsonl";

// One line of a recording, without the newline. The fields come in the order of IF-09 so a file reads well by eye.
std::string recording_header_text(const RecordingHeader& header);
std::string recording_line_text(const RecordingLine& line);

}  // namespace ondos::detail
