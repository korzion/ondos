// Receiver test board (B.5, issue #40): stands in for the platform on Dec 4 (B.9).
//   - sends GameInfo to the glove at 5 Hz,
//   - prints every GloveData it receives ("rx,<seq>,<t_us>,..."), echoes every 10th one (Echo, B-T1),
//   - runs serial commands: gameinfo on|off, vibration on|off, calibrate, haptic,<id>,<pct>,<ms> (B-T2/B-T3/B-T4).
// The lines and commands are described in the README of this folder.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_mac.h>

#include "CommandParser.h"
#include "GameInfoSource.h"
#include "LogFormat.h"
#include "PeriodicTimer.h"
#include "ReceiverLink.h"
#include "SerialLineReader.h"
#include "ondos_packets.h"

namespace {

constexpr uint32_t SERIAL_BAUD = 115200;
constexpr uint32_t GAME_INFO_PERIOD_US = 200000;  // 5 Hz (IF-01)
constexpr uint32_t GAME_INFO_MAX_LAG_US = GAME_INFO_PERIOD_US;
constexpr uint8_t MAX_RX_LINES_PER_LOOP = 8;  // so a serial command is never stuck behind a long print queue
constexpr size_t LINE_CAPACITY = 96;

ondos::ReceiverLink receiver_link;
ondos::GameInfoSource game_info;
ondos::SerialLineReader line_reader;
ondos::PeriodicTimer game_info_timer(GAME_INFO_PERIOD_US, GAME_INFO_MAX_LAG_US);

void printLine(const char* line) { Serial.println(line); }

void printAck(const char* command, uint32_t t_us) {
  char line[LINE_CAPACITY];
  ondos::formatAck(line, sizeof(line), command, t_us);
  printLine(line);
}

void printError(const char* word) {
  char line[LINE_CAPACITY];
  ondos::formatError(line, sizeof(line), word);
  printLine(line);
}

void sendHaptic(const ondos::ParsedCommand& command, uint32_t t_us) {
  ondos::espnow::Haptic packet{};
  packet.msg_type = ondos::espnow::MSG_HAPTIC;
  packet.pattern_id = command.pattern_id;
  packet.intensity_pct = command.intensity_pct;
  packet.duration_ms = command.duration_ms;
  if (receiver_link.sendHaptic(packet)) {
    printAck("haptic", t_us);
  } else {
    printError("haptic_send");
  }
}

void runCommand(const ondos::ParsedCommand& command) {
  const uint32_t t_us = micros();  // the time of the command, taken before anything else
  switch (command.kind) {
    case ondos::CommandKind::GameInfoOn:
      game_info.setSending(true);
      printAck("gameinfo_on", t_us);
      break;
    case ondos::CommandKind::GameInfoOff:
      game_info.setSending(false);
      printAck("gameinfo_off", t_us);
      break;
    case ondos::CommandKind::VibrationOn:
      game_info.setVibration(true, command.has_intensity ? command.intensity_pct : -1);
      printAck("vibration_on", t_us);
      break;
    case ondos::CommandKind::VibrationOff:
      game_info.setVibration(false);
      printAck("vibration_off", t_us);
      break;
    case ondos::CommandKind::Calibrate:
      game_info.requestCalibrate(millis());
      printAck("calibrate", t_us);
      break;
    case ondos::CommandKind::Haptic:
      sendHaptic(command, t_us);
      break;
    case ondos::CommandKind::Invalid:
      printError(command.name);
      break;
  }
}

void readSerialCommands() {
  while (Serial.available() > 0) {
    if (!line_reader.feed(static_cast<char>(Serial.read()))) {
      continue;
    }
    if (line_reader.isOverflow()) {
      printError("line_too_long");
      continue;
    }
    const ondos::ParsedCommand command = ondos::parseCommand(line_reader.line());
    if (!ondos::isBlankOrComment(command)) {
      runCommand(command);
    }
  }
}

void sendGameInfoWhenDue() {
  if (game_info.isSending() && game_info_timer.due(micros())) {
    receiver_link.sendGameInfo(game_info.build(millis()));
  }
}

void printReceivedGloveData() {
  ondos::GloveDataEvent event;
  for (uint8_t printed = 0; printed < MAX_RX_LINES_PER_LOOP && receiver_link.consumeGloveData(event); ++printed) {
    char line[LINE_CAPACITY];
    ondos::formatRx(line, sizeof(line), event.seq, event.t_us, event.tilt_x_deg, event.tilt_y_deg,
                    event.is_calibrated);
    printLine(line);
  }
  if (receiver_link.takeDroppedCount() > 0) {
    printError("rx_queue_full");
  }
  if (receiver_link.takeEchoSendFailCount() > 0) {
    printError("echo_send");
  }
}

}  // namespace

void setup() {
  Serial.begin(SERIAL_BAUD);
  if (!receiver_link.begin()) {
    printError("esp_now_init");
    return;
  }
  // esp_read_mac, not WiFi.macAddress(): that one returned 00:00:00:00:00:00 here, right after the start of the Wi-Fi.
  uint8_t mac[6] = {};
  esp_read_mac(mac, ESP_MAC_WIFI_STA);
  char mac_text[18];
  snprintf(mac_text, sizeof(mac_text), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  char line[LINE_CAPACITY];
  ondos::formatReady(line, sizeof(line), mac_text);
  printLine(line);
}

void loop() {
  readSerialCommands();
  sendGameInfoWhenDue();
  printReceivedGloveData();
}
