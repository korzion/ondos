#include "ReceiverLink.h"

#include <cstring>

#include "EchoPolicy.h"

namespace ondos {

ReceiverLink* ReceiverLink::instance_ = nullptr;

bool ReceiverLink::begin(const uint8_t glove_mac[MAC_LEN]) {
  std::memcpy(glove_mac_, glove_mac, MAC_LEN);

  WiFi.mode(WIFI_STA);
  WiFi.disconnect();

  if (esp_now_init() != ESP_OK) {
    return false;
  }
  instance_ = this;
  if (esp_now_register_recv_cb(onDataRecv) != ESP_OK) {
    esp_now_deinit();
    instance_ = nullptr;
    return false;
  }

  esp_now_peer_info_t peer_info{};
  std::memcpy(peer_info.peer_addr, glove_mac_, MAC_LEN);
  peer_info.channel = 0;  // the channel the board is on; both boards are in STA mode without a network
  peer_info.encrypt = false;
  const esp_err_t add_error = esp_now_add_peer(&peer_info);
  if (add_error != ESP_OK && add_error != ESP_ERR_ESPNOW_EXIST) {
    esp_now_deinit();
    instance_ = nullptr;
    return false;
  }
  return true;
}

void ReceiverLink::onDataRecv(const esp_now_recv_info_t* info, const uint8_t* data, int len) {
  if (instance_ == nullptr || info == nullptr || data == nullptr || len <= 0) {
    return;
  }
  instance_->handleRecv(info->src_addr, data, len);
}

void ReceiverLink::handleRecv(const uint8_t* src_mac, const uint8_t* data, int len) {
  const uint32_t t_us = micros();  // first, so the time is as close to the arrival as possible
  if (std::memcmp(src_mac, glove_mac_, MAC_LEN) != 0) {
    return;
  }
  if (data[0] != espnow::MSG_GLOVE_DATA || len != static_cast<int>(sizeof(espnow::GloveData))) {
    return;  // GloveStatus and anything else are not needed by the tests
  }
  espnow::GloveData packet{};
  std::memcpy(&packet, data, sizeof(packet));
  if (shouldEcho(packet.seq) && !sendEcho(packet.seq)) {
    portENTER_CRITICAL(&mux_);
    ++echo_send_failed_;  // no printing here: loop() reports it
    portEXIT_CRITICAL(&mux_);
  }
  GloveDataEvent event;
  event.seq = packet.seq;
  event.t_us = t_us;
  event.tilt_x_deg = packet.hand_tilt_x_deg;
  event.tilt_y_deg = packet.hand_tilt_y_deg;
  event.is_calibrated = packet.is_calibrated != 0;
  push(event);
}

bool ReceiverLink::sendEcho(uint16_t seq) {
  espnow::Echo echo{};
  echo.msg_type = espnow::MSG_ECHO;
  echo.seq = seq;
  return send(&echo, sizeof(echo));
}

void ReceiverLink::push(const GloveDataEvent& event) {
  portENTER_CRITICAL(&mux_);
  if (count_ >= QUEUE_CAPACITY) {
    ++dropped_;
  } else {
    queue_[(head_ + count_) % QUEUE_CAPACITY] = event;
    ++count_;
  }
  portEXIT_CRITICAL(&mux_);
}

bool ReceiverLink::consumeGloveData(GloveDataEvent& out) {
  bool has_event = false;
  portENTER_CRITICAL(&mux_);
  if (count_ > 0) {
    out = queue_[head_];
    head_ = (head_ + 1) % QUEUE_CAPACITY;
    --count_;
    has_event = true;
  }
  portEXIT_CRITICAL(&mux_);
  return has_event;
}

uint32_t ReceiverLink::takeDroppedCount() {
  portENTER_CRITICAL(&mux_);
  const uint32_t dropped = dropped_;
  dropped_ = 0;
  portEXIT_CRITICAL(&mux_);
  return dropped;
}

uint32_t ReceiverLink::takeEchoSendFailCount() {
  portENTER_CRITICAL(&mux_);
  const uint32_t failed = echo_send_failed_;
  echo_send_failed_ = 0;
  portEXIT_CRITICAL(&mux_);
  return failed;
}

bool ReceiverLink::sendGameInfo(const espnow::GameInfo& packet) { return send(&packet, sizeof(packet)); }

bool ReceiverLink::sendHaptic(const espnow::Haptic& packet) { return send(&packet, sizeof(packet)); }

bool ReceiverLink::send(const void* packet, size_t size) {
  return esp_now_send(glove_mac_, static_cast<const uint8_t*>(packet), size) == ESP_OK;
}

}  // namespace ondos
