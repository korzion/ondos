// Host unit tests for the receiver logic that has no Arduino code in it (command parser, line reader, timer,
// echo rule, GameInfo source, log lines). Run from the repository root:
//   g++ -std=gnu++17 -Wall -Wextra -Werror -Ishared/firmware/include glove-controller/receiver/src/CommandParser.cpp glove-controller/receiver/src/GameInfoSource.cpp glove-controller/receiver/src/LogFormat.cpp glove-controller/receiver/src/SerialLineReader.cpp glove-controller/receiver/test/test_receiver_logic.cpp -o /tmp/test_receiver && /tmp/test_receiver
#include <cstdint>
#include <cstring>
#include <iostream>
#include <string>

#include "../src/CommandParser.h"
#include "../src/EchoPolicy.h"
#include "../src/GameInfoSource.h"
#include "../src/LogFormat.h"
#include "../src/PeriodicTimer.h"
#include "../src/SerialLineReader.h"

using namespace ondos;

namespace {

int g_passed = 0;
int g_failed = 0;

void check(const char* name, bool ok) {
  if (ok) {
    g_passed += 1;
    return;
  }
  g_failed += 1;
  std::cerr << "  FAIL  " << name << "\n";
}

bool is(const char* line, CommandKind kind) { return parseCommand(line).kind == kind; }

// ------------------------------------------------------------------ CommandParser
void testGameInfoCommands() {
  check("gameinfo off", is("gameinfo off", CommandKind::GameInfoOff));
  check("gameinfo,off (comma)", is("gameinfo,off", CommandKind::GameInfoOff));
  check("gameinfo on", is("gameinfo on", CommandKind::GameInfoOn));
  check("extra spaces", is("  gameinfo    off  ", CommandKind::GameInfoOff));
  check("gameinfo without argument", is("gameinfo", CommandKind::Invalid));
  check("gameinfo with a wrong argument", is("gameinfo maybe", CommandKind::Invalid));
  check("gameinfo off with extra word", is("gameinfo off now", CommandKind::Invalid));
  check("uppercase is not accepted", is("GAMEINFO OFF", CommandKind::Invalid));
}

void testCalibrateAndVibration() {
  check("calibrate", is("calibrate", CommandKind::Calibrate));
  check("calibrate with an argument", is("calibrate now", CommandKind::Invalid));
  check("vibration off", is("vibration off", CommandKind::VibrationOff));
  check("vibration on", is("vibration on", CommandKind::VibrationOn));
  check("vibration on without intensity", !parseCommand("vibration on").has_intensity);
  const ParsedCommand with_comma = parseCommand("vibration on,80");
  check("vibration on,80", with_comma.kind == CommandKind::VibrationOn && with_comma.has_intensity &&
                               with_comma.intensity_pct == 80);
  const ParsedCommand with_space = parseCommand("vibration on 35");
  check("vibration on 35", with_space.kind == CommandKind::VibrationOn && with_space.intensity_pct == 35);
  check("vibration on,100 is the limit", parseCommand("vibration on,100").kind == CommandKind::VibrationOn);
  check("vibration on,101", is("vibration on,101", CommandKind::Invalid));
  check("vibration on,x", is("vibration on,x", CommandKind::Invalid));
  check("vibration alone", is("vibration", CommandKind::Invalid));
  check("vibration off with intensity", is("vibration off,5", CommandKind::Invalid));
}

void testHaptic() {
  const ParsedCommand haptic = parseCommand("haptic,1,50,300");
  check("haptic fields", haptic.kind == CommandKind::Haptic && haptic.pattern_id == 1 && haptic.intensity_pct == 50 &&
                             haptic.duration_ms == 300);
  const ParsedCommand spaced = parseCommand("haptic 4 100 1000");
  check("haptic with spaces", spaced.kind == CommandKind::Haptic && spaced.pattern_id == 4 && spaced.duration_ms == 1000);
  const ParsedCommand limits = parseCommand("haptic,255,100,65535");
  check("haptic at the limits", limits.kind == CommandKind::Haptic && limits.pattern_id == 255 &&
                                    limits.intensity_pct == 100 && limits.duration_ms == 65535);
  const ParsedCommand zeros = parseCommand("haptic,0,0,0");
  check("haptic zeros", zeros.kind == CommandKind::Haptic && zeros.pattern_id == 0 && zeros.duration_ms == 0);
  check("haptic pattern above 255", is("haptic,256,50,300", CommandKind::Invalid));
  check("haptic intensity above 100", is("haptic,1,101,300", CommandKind::Invalid));
  check("haptic duration above 65535", is("haptic,1,50,65536", CommandKind::Invalid));
  check("haptic with a missing field", is("haptic,1,50", CommandKind::Invalid));
  check("haptic with an extra field", is("haptic,1,50,300,7", CommandKind::Invalid));
  check("haptic negative", is("haptic,1,-5,300", CommandKind::Invalid));
  check("haptic with a letter", is("haptic,1,5a,300", CommandKind::Invalid));
  check("haptic with empty fields", is("haptic,,50,300", CommandKind::Invalid));
}

void testBlankLongAndUnknown() {
  check("empty line is blank", isBlankOrComment(parseCommand("")));
  check("spaces are blank", isBlankOrComment(parseCommand("   \t ")));
  check("comment is skipped", isBlankOrComment(parseCommand("# pattern,intensity,duration")));
  check("null line is blank", isBlankOrComment(parseCommand(nullptr)));
  const ParsedCommand unknown = parseCommand("foo bar");
  check("unknown command is invalid, not blank", unknown.kind == CommandKind::Invalid && !isBlankOrComment(unknown));
  check("unknown command keeps its first word", std::strcmp(unknown.name, "foo") == 0);
  const ParsedCommand long_word = parseCommand("abcdefghijklmnopqrstuvwxyz 1");
  check("a long word is cut in the name", long_word.kind == CommandKind::Invalid && std::strlen(long_word.name) == 15);
  check("too many words", is("haptic,1,2,3,4,5,6", CommandKind::Invalid));
}

// ------------------------------------------------------------------ SerialLineReader
std::string feedAll(SerialLineReader& reader, const char* text, bool* overflow = nullptr) {
  std::string last;
  for (const char* p = text; *p != '\0'; ++p) {
    if (reader.feed(*p)) {
      last = reader.line();
      if (overflow != nullptr) {
        *overflow = reader.isOverflow();
      }
    }
  }
  return last;
}

void testSerialLineReader() {
  SerialLineReader reader;
  check("a line ends at LF", feedAll(reader, "gameinfo off\n") == "gameinfo off");
  check("CR LF is the same", feedAll(reader, "calibrate\r\n") == "calibrate");
  check("an empty line", feedAll(reader, "\n").empty());
  check("no line before the end", !reader.feed('x'));
  check("the reader starts clean after a line", feedAll(reader, "y\n") == "xy");

  SerialLineReader long_reader;
  bool overflow = false;
  const std::string too_long(SerialLineReader::MAX_LINE_LENGTH + 10, 'a');
  feedAll(long_reader, (too_long + "\n").c_str(), &overflow);
  check("a too long line reports overflow", overflow);
  bool next_overflow = true;
  check("the next line is fine", feedAll(long_reader, "calibrate\n", &next_overflow) == "calibrate" && !next_overflow);
  const std::string exactly_full(SerialLineReader::MAX_LINE_LENGTH, 'b');
  feedAll(long_reader, (exactly_full + "\n").c_str(), &overflow);
  check("a line of exactly the maximum length is fine", !overflow);
}

// ------------------------------------------------------------------ PeriodicTimer, EchoPolicy
void testPeriodicTimer() {
  PeriodicTimer timer(200000, 200000);
  check("fires at the first call", timer.due(1000000));
  check("not before a period", !timer.due(1100000));
  check("not just before", !timer.due(1199999));
  check("fires after a period", timer.due(1200000));
  check("drift-free: a late call keeps the grid", timer.due(1405000));  // 5 ms late, next is 1600000
  check("the next one is on the grid, not 200 ms after the late call", !timer.due(1599999) && timer.due(1600000));
  check("a call that is late by a whole period restarts from now", timer.due(2200000));  // late by 400 ms
  check("and the next one is a period after that call", !timer.due(2399999) && timer.due(2400000));
}

void testPeriodicTimerWrap() {
  PeriodicTimer timer(200000, 200000);
  const uint32_t start = 0xFFFFFFFFu - 100000u;  // wraps after 100 ms
  check("wrap: first call", timer.due(start));
  check("wrap: not yet", !timer.due(start + 150000u));
  check("wrap: due after the wrap", timer.due(start + 200000u));
  check("wrap: and not twice", !timer.due(start + 200001u));
}

void testEchoPolicy() {
  check("seq 0 is echoed", shouldEcho(0));
  check("seq 10 is echoed", shouldEcho(10));
  check("seq 1..9 are not", !shouldEcho(1) && !shouldEcho(5) && !shouldEcho(9));
  check("seq 65530 is echoed", shouldEcho(65530));
  check("seq 65535 is not", !shouldEcho(65535));
  int echoed = 0;
  for (uint16_t seq = 0; seq < 3000; ++seq) {
    echoed += shouldEcho(seq) ? 1 : 0;
  }
  check("one in ten", echoed == 300);
}

// ------------------------------------------------------------------ GameInfoSource
void testGameInfoDefaults() {
  GameInfoSource source;
  const espnow::GameInfo packet = source.build(0);
  check("msg_type", packet.msg_type == espnow::MSG_GAME_INFO);
  check("glove mode, playing", packet.mode == static_cast<uint8_t>(Mode::Glove) &&
                                   packet.state == static_cast<uint8_t>(State::Playing));
  check("vibration on at 100 %", packet.is_vibration_enabled == 1 && packet.vibration_intensity_pct == 100);
  check("no calibrate request", packet.calibrate_request == 0);
  check("sends by default", source.isSending());
  source.setSending(false);
  check("gameinfo off", !source.isSending());
  source.setSending(true);
  check("gameinfo on again", source.isSending());
}

void testGameInfoVibration() {
  GameInfoSource source;
  source.setVibration(false);
  check("vibration off", source.build(0).is_vibration_enabled == 0 && source.build(0).vibration_intensity_pct == 100);
  source.setVibration(true, 80);
  check("vibration on at 80 %", source.build(0).is_vibration_enabled == 1 && source.build(0).vibration_intensity_pct == 80);
  source.setVibration(true);
  check("on without intensity keeps 80 %", source.build(0).vibration_intensity_pct == 80);
  source.setVibration(true, 0);
  check("0 % is a valid intensity", source.build(0).vibration_intensity_pct == 0);
}

void testGameInfoCalibrate() {
  GameInfoSource source;
  source.requestCalibrate(1000);
  check("calibrate_request right away", source.build(1000).calibrate_request == 1);
  check("still on inside the hold time", source.build(1999).calibrate_request == 1);
  check("off after the hold time", source.build(2000).calibrate_request == 0);
  check("stays off", source.build(5000).calibrate_request == 0);

  GameInfoSource wrap;
  const uint32_t before_wrap = 0xFFFFFF00u;
  wrap.requestCalibrate(before_wrap);
  check("hold time across the millis() wrap: on before the wrap", wrap.build(before_wrap + 100u).calibrate_request == 1);
  check("hold time across the millis() wrap: on after the wrap", wrap.build(before_wrap + 500u).calibrate_request == 1);
  check("hold time across the millis() wrap: off", wrap.build(before_wrap + 1000u).calibrate_request == 0);
}

// ------------------------------------------------------------------ LogFormat
void testLogFormat() {
  char line[96];
  formatRx(line, sizeof(line), 12, 3456789u, 1.5f, -2.25f, false);
  check("rx line", std::strcmp(line, "rx,12,3456789,1.50,-2.25,0") == 0);
  formatRx(line, sizeof(line), 13, 3476789u, 0.5f, 0.0f, true);
  check("rx line, calibrated", std::strcmp(line, "rx,13,3476789,0.50,0.00,1") == 0);
  formatRx(line, sizeof(line), 65535, 4294967295u, 0.0f, 0.0f, false);
  check("rx line with the largest numbers", std::strcmp(line, "rx,65535,4294967295,0.00,0.00,0") == 0);
  formatAck(line, sizeof(line), "gameinfo_off", 100u);
  check("ack line", std::strcmp(line, "ok,gameinfo_off,100") == 0);
  formatError(line, sizeof(line), "foo");
  check("error line", std::strcmp(line, "err,foo") == 0);
  formatReady(line, sizeof(line), "20:50:0D:2A:11:1C");
  check("ready line", std::strcmp(line, "ready,20:50:0D:2A:11:1C") == 0);

  char small[8];
  const size_t length = formatRx(small, sizeof(small), 12, 34567u, 1.0f, 2.0f, false);
  check("a small buffer is cut and ends with 0", length == 7 && std::strcmp(small, "rx,12,3") == 0);
  check("no buffer", formatAck(nullptr, 0, "x", 0) == 0);
}

}  // namespace

int main() {
  testGameInfoCommands();
  testCalibrateAndVibration();
  testHaptic();
  testBlankLongAndUnknown();
  testSerialLineReader();
  testPeriodicTimer();
  testPeriodicTimerWrap();
  testEchoPolicy();
  testGameInfoDefaults();
  testGameInfoVibration();
  testGameInfoCalibrate();
  testLogFormat();
  std::cout << g_passed << " checks passed, " << g_failed << " failed\n";
  return g_failed == 0 ? 0 : 1;
}
