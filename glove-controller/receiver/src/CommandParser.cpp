#include "CommandParser.h"

#include <cstring>

namespace ondos {

namespace {

constexpr uint8_t MAX_WORDS = 5;
constexpr uint8_t MAX_WORD_LENGTH = 15;
constexpr uint32_t MAX_INTENSITY_PCT = 100;
constexpr uint32_t MAX_PATTERN_ID = 255;
constexpr uint32_t MAX_DURATION_MS = 65535;
constexpr uint32_t DECIMAL_BASE = 10;
constexpr char COMMENT_CHAR = '#';

struct Words {
  char text[MAX_WORDS][MAX_WORD_LENGTH + 1] = {};
  uint8_t count = 0;
  bool is_too_long = false;  // more words than MAX_WORDS, or a word longer than MAX_WORD_LENGTH
};

bool isSeparator(char c) { return c == ' ' || c == ',' || c == '\t'; }

Words splitWords(const char* line) {
  Words words;
  const char* p = line;
  while (*p != '\0') {
    while (*p != '\0' && isSeparator(*p)) {
      ++p;
    }
    if (*p == '\0') {
      break;
    }
    if (words.count >= MAX_WORDS) {
      words.is_too_long = true;
      break;
    }
    uint8_t length = 0;
    while (*p != '\0' && !isSeparator(*p)) {
      if (length >= MAX_WORD_LENGTH) {
        words.is_too_long = true;
      } else {
        words.text[words.count][length++] = *p;
      }
      ++p;
    }
    words.text[words.count][length] = '\0';
    ++words.count;
  }
  return words;
}

// Digits only (no sign, no spaces, no empty word); false when the value is above max.
bool parseUnsigned(const char* word, uint32_t max, uint32_t& out) {
  if (word[0] == '\0') {
    return false;
  }
  uint32_t value = 0;
  for (const char* p = word; *p != '\0'; ++p) {
    if (*p < '0' || *p > '9') {
      return false;
    }
    value = value * DECIMAL_BASE + static_cast<uint32_t>(*p - '0');
    if (value > max) {
      return false;
    }
  }
  out = value;
  return true;
}

bool isWord(const char* word, const char* expected) { return std::strcmp(word, expected) == 0; }

ParsedCommand parseHaptic(const Words& words, ParsedCommand command) {
  uint32_t pattern_id = 0, intensity_pct = 0, duration_ms = 0;
  const bool is_valid = words.count == 4 && parseUnsigned(words.text[1], MAX_PATTERN_ID, pattern_id) &&
                        parseUnsigned(words.text[2], MAX_INTENSITY_PCT, intensity_pct) &&
                        parseUnsigned(words.text[3], MAX_DURATION_MS, duration_ms);
  if (!is_valid) {
    return command;
  }
  command.kind = CommandKind::Haptic;
  command.pattern_id = static_cast<uint8_t>(pattern_id);
  command.intensity_pct = static_cast<uint8_t>(intensity_pct);
  command.duration_ms = static_cast<uint16_t>(duration_ms);
  return command;
}

ParsedCommand parseVibration(const Words& words, ParsedCommand command) {
  if (words.count == 2 && isWord(words.text[1], "off")) {
    command.kind = CommandKind::VibrationOff;
  } else if (words.count == 2 && isWord(words.text[1], "on")) {
    command.kind = CommandKind::VibrationOn;
  } else if (words.count == 3 && isWord(words.text[1], "on")) {
    uint32_t intensity_pct = 0;
    if (parseUnsigned(words.text[2], MAX_INTENSITY_PCT, intensity_pct)) {
      command.kind = CommandKind::VibrationOn;
      command.has_intensity = true;
      command.intensity_pct = static_cast<uint8_t>(intensity_pct);
    }
  }
  return command;
}

}  // namespace

ParsedCommand parseCommand(const char* line) {
  ParsedCommand command;
  if (line == nullptr) {
    return command;
  }
  const Words words = splitWords(line);
  if (words.count == 0 || words.text[0][0] == COMMENT_CHAR) {
    return command;
  }
  std::strncpy(command.name, words.text[0], ParsedCommand::NAME_CAPACITY - 1);
  if (words.is_too_long) {
    return command;
  }
  if (isWord(words.text[0], "gameinfo") && words.count == 2) {
    if (isWord(words.text[1], "on")) {
      command.kind = CommandKind::GameInfoOn;
    } else if (isWord(words.text[1], "off")) {
      command.kind = CommandKind::GameInfoOff;
    }
  } else if (isWord(words.text[0], "calibrate") && words.count == 1) {
    command.kind = CommandKind::Calibrate;
  } else if (isWord(words.text[0], "vibration")) {
    return parseVibration(words, command);
  } else if (isWord(words.text[0], "haptic")) {
    return parseHaptic(words, command);
  }
  return command;
}

bool isBlankOrComment(const ParsedCommand& command) {
  return command.kind == CommandKind::Invalid && command.name[0] == '\0';
}

}  // namespace ondos
