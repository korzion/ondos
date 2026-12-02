#include "EspNowLink.h"
#include <cstring>

namespace ondos {

EspNowLink* EspNowLink::instance_ = nullptr;

bool EspNowLink::begin(const uint8_t peer_mac[MAC_LEN]) {
  std::memcpy(peer_mac_, peer_mac, MAC_LEN);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();
  // ASSUMPTION (B.4, B-R1): the ESP32-C3 Super Mini loses ESP-NOW packets at full TX power (board antenna
  // design); bench 2026-11-30: 1.5-30 % loss at full power, 0 % at 8.5 dBm, also while the motor runs.
  WiFi.setTxPower(WIFI_POWER_8_5dBm);

  if (esp_now_init() != ESP_OK) {
    return false;
  }

  instance_ = this;
  if (esp_now_register_recv_cb(onDataRecv) != ESP_OK) {
    esp_now_deinit();
    instance_ = nullptr;
    return false;
  }

  if (!esp_now_is_peer_exist(peer_mac_)) {
    esp_now_peer_info_t peer_info{};
    std::memcpy(peer_info.peer_addr, peer_mac_, MAC_LEN);
    peer_info.channel = 0;
    peer_info.encrypt = false;

    const esp_err_t add_err = esp_now_add_peer(&peer_info);
    if (add_err != ESP_OK && add_err != ESP_ERR_ESPNOW_EXIST) {
      esp_now_deinit();
      instance_ = nullptr;
      return false;
    }
  }

  initialized_ = true;
  return true;
}

void EspNowLink::onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (instance_ == nullptr || info == nullptr || data == nullptr || len <= 0) {
    return;
  }
  instance_->handleRecv(info->src_addr, data, len);
}

void EspNowLink::handleRecv(const uint8_t* src_mac, const uint8_t* data, int len) {
#ifdef ONDOS_B_T1_LOG
  const uint32_t recv_us = micros();  // first thing in the callback, so printing and the queue do not count
#endif
  if (std::memcmp(src_mac, peer_mac_, MAC_LEN) != 0) {
    return;
  }

  const uint8_t msg_type = data[0];
  if (msg_type == espnow::MSG_GAME_INFO && len == static_cast<int>(sizeof(espnow::GameInfo))) {
    espnow::GameInfo pkt{};
    std::memcpy(&pkt, data, sizeof(pkt));
    portENTER_CRITICAL(&mux_);
    rx_game_info_ = pkt;
    rx_game_info_pending_ = true;
    ++rx_game_info_count_;
    portEXIT_CRITICAL(&mux_);
  } else if (msg_type == espnow::MSG_HAPTIC && len == static_cast<int>(sizeof(espnow::Haptic))) {
    espnow::Haptic pkt{};
    std::memcpy(&pkt, data, sizeof(pkt));
    const uint32_t rx_us = micros();
    portENTER_CRITICAL(&mux_);
    rx_haptic_ = pkt;
    rx_haptic_us_ = rx_us;
    rx_haptic_pending_ = true;
    portEXIT_CRITICAL(&mux_);
#ifdef ONDOS_B_T1_LOG
  } else if (msg_type == espnow::MSG_ECHO && len == static_cast<int>(sizeof(espnow::Echo))) {
    // Test build only (B-T1, #41): the delay is measured on this clock, from the tx line of the same seq.
    espnow::Echo pkt{};
    std::memcpy(&pkt, data, sizeof(pkt));
    portENTER_CRITICAL(&mux_);
    echo_queue_.push(pkt.seq, recv_us);
    portEXIT_CRITICAL(&mux_);
#endif
  }
}

void EspNowLink::setStatus(uint8_t battery_pct, uint16_t firmware_version) {
  const uint8_t clamped_pct = (battery_pct > MAX_BATTERY_PCT) ? MAX_BATTERY_PCT : battery_pct;
  if (status_.battery_pct != clamped_pct || status_.firmware_version != firmware_version) {
    status_.msg_type = espnow::MSG_GLOVE_STATUS;
    status_.battery_pct = clamped_pct;
    status_.firmware_version = firmware_version;
    status_dirty_ = true;
  }
}

bool EspNowLink::sendGloveData(const GloveImuSample& imu_sample) {
  espnow::GloveData pkt{};
  pkt.msg_type = espnow::MSG_GLOVE_DATA;
  pkt.seq = seq_++;
  pkt.hand_tilt_x_deg = imu_sample.hand_tilt_x_deg;
  pkt.hand_tilt_y_deg = imu_sample.hand_tilt_y_deg;
  pkt.ax_m_s2 = imu_sample.ax_m_s2;
  pkt.ay_m_s2 = imu_sample.ay_m_s2;
  pkt.az_m_s2 = imu_sample.az_m_s2;
  pkt.gx_deg_s = imu_sample.gx_deg_s;
  pkt.gy_deg_s = imu_sample.gy_deg_s;
  pkt.gz_deg_s = imu_sample.gz_deg_s;
  pkt.is_calibrated = imu_sample.is_calibrated ? 1 : 0;

#ifdef ONDOS_B_T1_LOG
  // Test build only (B-T1, #41): the time is taken just before the send; the line is printed after it.
  // Every seq gets one line (tx or txfail), so a refused send is counted as lost by the script.
  const uint32_t send_us = micros();
  const bool is_sent = esp_now_send(peer_mac_, reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)) == ESP_OK;
  char line[BT1_LINE_CAPACITY];
  if (formatBt1Line(line, sizeof(line), is_sent ? BT1_KIND_TX : BT1_KIND_TX_FAIL, pkt.seq, send_us) > 0) {
    Serial.println(line);
  }
  return is_sent;
#else
  return esp_now_send(peer_mac_, reinterpret_cast<const uint8_t*>(&pkt), sizeof(pkt)) == ESP_OK;
#endif
}

bool EspNowLink::sendGloveStatus() {
  status_.msg_type = espnow::MSG_GLOVE_STATUS;
  return esp_now_send(peer_mac_, reinterpret_cast<const uint8_t*>(&status_), sizeof(status_)) ==
         ESP_OK;
}

void EspNowLink::update(uint32_t now_ms, const GloveImuSample& imu_sample) {
  if (!initialized_) {
    return;
  }

  // Track GameInfo freshness via receive counter (independent of consumeGameInfo())
  uint32_t rx_count = 0;
  portENTER_CRITICAL(&mux_);
  rx_count = rx_game_info_count_;
  portEXIT_CRITICAL(&mux_);

  if (rx_count != last_seen_game_info_count_) {
    last_seen_game_info_count_ = rx_count;
    ever_received_game_info_ = true;
    last_game_info_ms_ = now_ms;
  }

  const bool connected_now = isConnected(now_ms);
  if (was_connected_ && !connected_now) {
    disconnect_event_pending_ = true;
  }
  was_connected_ = connected_now;

  // 50 Hz GloveData transmission (drift-free += period with lag re-sync)
  if (!has_sent_data_) {
    last_data_tx_ms_ = now_ms;
    has_sent_data_ = true;
    sendGloveData(imu_sample);
  } else {
    const uint32_t elapsed_ms = now_ms - last_data_tx_ms_;
    if (elapsed_ms >= GLOVE_DATA_PERIOD_MS) {
      if (elapsed_ms >= MAX_TX_LAG_MS) {
        last_data_tx_ms_ = now_ms;
      } else {
        last_data_tx_ms_ += GLOVE_DATA_PERIOD_MS;
      }
      sendGloveData(imu_sample);
    }
  }

#ifdef ONDOS_B_T1_LOG
  printEchoLines();
#endif

  // 1 Hz and on-change GloveStatus transmission
  if (status_dirty_ || !has_sent_status_ || (now_ms - last_status_tx_ms_) >= GLOVE_STATUS_PERIOD_MS) {
    if (sendGloveStatus()) {
      last_status_tx_ms_ = now_ms;
      has_sent_status_ = true;
      status_dirty_ = false;
    }
  }
}

#ifdef ONDOS_B_T1_LOG
void EspNowLink::printEchoLines() {
  EchoEntry entry;
  while (true) {
    portENTER_CRITICAL(&mux_);
    const bool has_entry = echo_queue_.pop(entry);
    portEXIT_CRITICAL(&mux_);
    if (!has_entry) {
      break;
    }
    char line[BT1_LINE_CAPACITY];
    if (formatBt1Line(line, sizeof(line), BT1_KIND_ECHO, entry.seq, entry.t_us) > 0) {
      Serial.println(line);
    }
  }

  portENTER_CRITICAL(&mux_);
  const uint32_t dropped_count = echo_queue_.droppedCount();
  portEXIT_CRITICAL(&mux_);
  if (dropped_count != reported_echo_drop_count_) {
    reported_echo_drop_count_ = dropped_count;
    Serial.println(BT1_ERROR_ECHO_QUEUE_FULL);
  }
}
#endif

bool EspNowLink::consumeGameInfo(espnow::GameInfo& out) {
  bool pending = false;
  portENTER_CRITICAL(&mux_);
  if (rx_game_info_pending_) {
    out = rx_game_info_;
    rx_game_info_pending_ = false;
    pending = true;
  }
  portEXIT_CRITICAL(&mux_);

  if (pending) {
    last_game_info_ = out;
  }
  return pending;
}

bool EspNowLink::consumeHaptic(espnow::Haptic& out, uint32_t* out_rx_us) {
  bool pending = false;
  uint32_t rx_us = 0;
  portENTER_CRITICAL(&mux_);
  if (rx_haptic_pending_) {
    out = rx_haptic_;
    rx_us = rx_haptic_us_;
    rx_haptic_pending_ = false;
    pending = true;
  }
  portEXIT_CRITICAL(&mux_);

  if (pending && out_rx_us != nullptr) {
    *out_rx_us = rx_us;
  }
  return pending;
}

bool EspNowLink::consumeDisconnectEvent() {
  if (!disconnect_event_pending_) {
    return false;
  }
  disconnect_event_pending_ = false;
  return true;
}

bool EspNowLink::isConnected(uint32_t now_ms) const {
  if (!ever_received_game_info_) {
    return false;
  }
  return (now_ms - last_game_info_ms_) <= GAME_INFO_LOSS_MS;
}

}  // namespace ondos
