#pragma once
#include <cstdint>

#include "ondos_packets.h"

namespace ondos {

// The GameInfo the receiver sends to the glove, as the platform would (IF-01, 5 Hz).
// The serial commands change it: gameinfo on/off, vibration on/off, calibrate.
class GameInfoSource {
 public:
  static constexpr uint8_t DEFAULT_INTENSITY_PCT = 100;
  // ASSUMPTION (#40, B-T4): calibrate_request stays 1 for this long (5 GameInfo at 5 Hz), then goes back to 0.
  static constexpr uint32_t CALIBRATE_HOLD_MS = 1000;

  void setSending(bool is_sending) { is_sending_ = is_sending; }
  bool isSending() const { return is_sending_; }

  // intensity_pct < 0: keep the intensity that is set.
  void setVibration(bool is_enabled, int intensity_pct = -1);

  void requestCalibrate(uint32_t now_ms);

  // The packet to send now; calibrate_request is 1 inside the hold time of the last request.
  espnow::GameInfo build(uint32_t now_ms) const;

 private:
  bool is_sending_ = true;
  bool is_vibration_enabled_ = true;
  uint8_t vibration_intensity_pct_ = DEFAULT_INTENSITY_PCT;
  bool has_calibrate_request_ = false;
  uint32_t calibrate_until_ms_ = 0;
};

}  // namespace ondos
