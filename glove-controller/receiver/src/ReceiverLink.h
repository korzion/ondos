#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include <esp_now.h>

#include <cstddef>
#include <cstdint>

#include "ondos_packets.h"
#include "ondos_pairing.h"

namespace ondos {

// One GloveData as the receiver saw it: the arrival time is taken in the receive callback.
struct GloveDataEvent {
  uint16_t seq = 0;
  uint32_t t_us = 0;  // micros() of this board
  float tilt_x_deg = 0.0f;
  float tilt_y_deg = 0.0f;
  bool is_calibrated = false;  // B-T4: the script sees when the new calibration is in use
};

// ESP-NOW side of the receiver: takes GloveData from the glove, echoes every 10th one at once, and sends
// GameInfo and Haptic to the glove. Only packets from GLOVE_MAC are used (IF-01 Notes: pairing).
//
// ASSUMPTION (#41): Echo is sent inside the receive callback, so the round-trip time of B-T1 does not contain the
// time of the serial printing in loop(). The callback only copies the packet, sends the echo and queues the event.
// ASSUMPTION (single task): begin(), consume*() and send*() are called from loop(); only onDataRecv runs in the
// Wi-Fi task (the queue is protected by a mux).
class ReceiverLink {
 public:
  static constexpr uint8_t MAC_LEN = 6;
  static constexpr size_t QUEUE_CAPACITY = 64;  // about 1.3 s of GloveData at 50 Hz

  // Wi-Fi STA + ESP-NOW + the glove as the peer; false when ESP-NOW cannot start.
  bool begin(const uint8_t glove_mac[MAC_LEN] = GLOVE_MAC);

  bool consumeGloveData(GloveDataEvent& out);
  // GloveData that did not fit into the queue since the last call (the printing is too slow).
  uint32_t takeDroppedCount();
  // Echo packets that esp_now_send refused since the last call (B-T1 has fewer RTT samples).
  uint32_t takeEchoSendFailCount();

  bool sendGameInfo(const espnow::GameInfo& packet);
  bool sendHaptic(const espnow::Haptic& packet);

 private:
  static void onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len);
  void handleRecv(const uint8_t* src_mac, const uint8_t* data, int len);
  bool sendEcho(uint16_t seq);
  bool send(const void* packet, size_t size);
  void push(const GloveDataEvent& event);

  static ReceiverLink* instance_;

  uint8_t glove_mac_[MAC_LEN] = {};
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  GloveDataEvent queue_[QUEUE_CAPACITY];
  size_t head_ = 0;  // next to read
  size_t count_ = 0;
  uint32_t dropped_ = 0;
  uint32_t echo_send_failed_ = 0;
};

}  // namespace ondos
