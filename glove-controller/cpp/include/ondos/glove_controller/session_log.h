// The log of a bench session (#295), as glove-controller/tools/session_log.py: the lines of the glove and of the
// receiver with the time of the PC.
//
// The two boards have their own micros() clocks, so a test that needs both (B-T2, B-T3, B-T4) reads one file in which
// every line has the time of the PC when it arrived (the clock of bench_session.py, in seconds from its start):
//
//     <t_s> TAB <source> TAB <text>
//
// source is glove or receiver (a line of that board's serial port, as printed) or pc (what the script itself did: a
// command it sent to the receiver, or a marker such as case,3). LogEntry and the source names are in log_entry.h.
#pragma once

#include <string>
#include <string_view>
#include <vector>

#include "ondos/glove_controller/log_entry.h"

namespace ondos::glove_controller {

inline constexpr char kFieldSeparator = '\t';

// One line of the log, without its line end: the time with 4 decimals, the source and the text.
std::string format_entry(const LogEntry& entry);

// The entries of a log file, in the order of their time (two reader threads may write a line a moment after a later
// one; lines of the same time keep their order). A line that is cut off or garbled is skipped. The text is stripped of
// spaces at both ends.
std::vector<LogEntry> parse_log(std::string_view text);

// The texts of the glove and of the receiver lines of a log, each in the order of the file and not stripped (B-T1 reads
// them as glove.log and receiver.log). A line that is cut off or garbled is skipped.
struct SourceTexts {
  std::vector<std::string> glove;
  std::vector<std::string> receiver;
};
SourceTexts split_by_source(std::string_view text);

}  // namespace ondos::glove_controller
