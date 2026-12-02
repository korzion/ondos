#include "GameInfoSource.h"

namespace ondos {

void GameInfoSource::setVibration(bool is_enabled, int intensity_pct) {
  is_vibration_enabled_ = is_enabled;
  if (intensity_pct >= 0) {
    vibration_intensity_pct_ = static_cast<uint8_t>(intensity_pct);
  }
}

void GameInfoSource::requestCalibrate(uint32_t now_ms) {
  has_calibrate_request_ = true;
  calibrate_until_ms_ = now_ms + CALIBRATE_HOLD_MS;
}

espnow::GameInfo GameInfoSource::build(uint32_t now_ms) const {
  espnow::GameInfo packet{};
  packet.msg_type = espnow::MSG_GAME_INFO;
  // ASSUMPTION (#40): the receiver plays the platform in glove mode while playing.
  packet.mode = static_cast<uint8_t>(Mode::Glove);
  packet.state = static_cast<uint8_t>(State::Playing);
  packet.is_vibration_enabled = is_vibration_enabled_ ? 1 : 0;
  packet.vibration_intensity_pct = vibration_intensity_pct_;
  const bool is_calibrating = has_calibrate_request_ && static_cast<int32_t>(calibrate_until_ms_ - now_ms) > 0;
  packet.calibrate_request = is_calibrating ? 1 : 0;
  return packet;
}

}  // namespace ondos
