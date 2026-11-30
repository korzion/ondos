#pragma once
#include <cstdint>

namespace ondos {

enum class CommandKind : uint8_t {
  Invalid,
  GameInfoOn,
  GameInfoOff,
  VibrationOn,
  VibrationOff,
  Calibrate,
  Haptic,
};

// One serial command line, parsed. Only the fields of its kind are used.
struct ParsedCommand {
  static constexpr uint8_t NAME_CAPACITY = 16;

  CommandKind kind = CommandKind::Invalid;
  char name[NAME_CAPACITY] = {};  // first word of the line (for the error line and the acknowledgement)
  bool has_intensity = false;     // VibrationOn: an intensity was given
  uint8_t pattern_id = 0;         // Haptic
  uint8_t intensity_pct = 0;      // Haptic, VibrationOn
  uint16_t duration_ms = 0;       // Haptic
};

// Serial commands of the receiver (B-T2, B-T3, B-T4); words are separated by spaces or commas:
//   gameinfo on | gameinfo off
//   vibration on [<intensity_pct>] | vibration off
//   calibrate
//   haptic,<pattern_id>,<intensity_pct>,<duration_ms>
// ASSUMPTION (#40): a space and a comma are both separators, so "gameinfo off" and "gameinfo,off" are the same.
// Lowercase only. An empty line or a line that starts with '#' gives kind Invalid with an empty name (skip it).
ParsedCommand parseCommand(const char* line);

// True for an empty line or a comment: the caller does not answer it.
bool isBlankOrComment(const ParsedCommand& command);

}  // namespace ondos
