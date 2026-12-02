#pragma once
#include <Arduino.h>
#include <esp_now.h>
#include <WiFi.h>
#include <cstdint>

#include "ImuFilter.h"
#include "ondos_packets.h"
#include "ondos_pairing.h"
#ifdef ONDOS_B_T1_LOG
#include "Bt1Log.h"
#include "EchoQueue.h"
#endif

namespace ondos {

// ASSUMPTION (B.5): EspNowLink defers incoming GameInfo, Haptic, and 1 s
// disconnect events via thread-safe consume*() methods so main.cpp can drive
// HapticController from loop() instead of inside the Wi-Fi receive callback.
// ASSUMPTION (B-R4 / B-T3): No disconnect event fires at boot if the platform
// has never been seen yet (was_connected_ starts false).
// ASSUMPTION (Single-task): begin(), update(), setStatus(), and consume*()
// are called from the main Arduino loop task; only onDataRecv runs in Wi-Fi context.
class EspNowLink {
 public:
  static constexpr uint8_t MAC_LEN = 6;
  static constexpr uint32_t GLOVE_DATA_PERIOD_MS = 20;      // 50 Hz (IF-01)
  static constexpr uint32_t MAX_TX_LAG_MS = 40;             // Re-sync if >= 2 periods behind
  static constexpr uint32_t GLOVE_STATUS_PERIOD_MS = 1000;  // 1 Hz (IF-01)
  static constexpr uint8_t MAX_BATTERY_PCT = 100;

  // Initializes Wi-Fi STA + ESP-NOW and registers the platform peer (safe to re-call).
  bool begin(const uint8_t peer_mac[MAC_LEN] = PLATFORM_MAC);

  // Call every loop(): sends GloveData (50 Hz), GloveStatus (1 Hz / on change),
  // and monitors the 1 s GameInfo disconnect watchdog.
  void update(uint32_t now_ms, const GloveImuSample& imu_sample);

  // Updates GloveStatus fields (clamps battery_pct to 0..100) and schedules immediate send if changed.
  void setStatus(uint8_t battery_pct, uint16_t firmware_version);

  // Thread-safe event consumers for loop()
  bool consumeGameInfo(espnow::GameInfo& out);
  bool consumeHaptic(espnow::Haptic& out, uint32_t* out_rx_us = nullptr);
  bool consumeDisconnectEvent();

  bool isConnected(uint32_t now_ms) const;
  espnow::GameInfo getLastGameInfo() const { return last_game_info_; }

 private:
#ifdef ONDOS_B_T1_LOG
  // Test build only (B-T1): prints the Echo lines of the callback; the tx line is printed by sendGloveData().
  void printEchoLines();
#endif
  static void onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len);
  void handleRecv(const uint8_t* src_mac, const uint8_t* data, int len);
  bool sendGloveData(const GloveImuSample& imu_sample);
  bool sendGloveStatus();

  static EspNowLink* instance_;

  bool initialized_ = false;
  uint8_t peer_mac_[MAC_LEN] = {};

  uint16_t seq_ = 0;
  uint32_t last_data_tx_ms_ = 0;
  bool has_sent_data_ = false;

  espnow::GloveStatus status_{};
  bool status_dirty_ = true;
  uint32_t last_status_tx_ms_ = 0;
  bool has_sent_status_ = false;

  // Protected by mux_ between Wi-Fi recv callback and loop()
  portMUX_TYPE mux_ = portMUX_INITIALIZER_UNLOCKED;
  espnow::GameInfo rx_game_info_{};
  bool rx_game_info_pending_ = false;
  uint32_t rx_game_info_count_ = 0;
  espnow::Haptic rx_haptic_{};
  uint32_t rx_haptic_us_ = 0;
  bool rx_haptic_pending_ = false;

  // Main-loop connection tracking
  espnow::GameInfo last_game_info_{};
  uint32_t last_seen_game_info_count_ = 0;
  bool ever_received_game_info_ = false;
  uint32_t last_game_info_ms_ = 0;
  bool was_connected_ = false;
  bool disconnect_event_pending_ = false;

#ifdef ONDOS_B_T1_LOG
  EchoQueue echo_queue_;  // protected by mux_, like the other events of the receive callback
  uint32_t reported_echo_drop_count_ = 0;  // loop() only: drops already reported with an err line
#endif
};

}  // namespace ondos
