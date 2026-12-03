#pragma once
#include <Arduino.h>

#include "ondos_packets.h"

namespace ondos {

// Plays the IF-01 vibration patterns without blocking loop().
// ASSUMPTION (B.4): the glove board has one coin motor (GPIO4, 2N2222 driver),
// not three; all patterns use this one motor.
// ASSUMPTION (B.5): play_pattern() only starts a pattern; update() must be
// called every loop() pass to time the pulses.
class HapticController {
 public:
  static constexpr int DEFAULT_MOTOR_PIN = 4;
  // Local id for the glove's own "disconnected" pattern: IF-01 gives it no wire pattern_id.
  static constexpr uint8_t PATTERN_DISCONNECTED = 0;
  static constexpr uint8_t DISCONNECTED_INTENSITY_PCT = 100;
  static constexpr uint8_t MAX_INTENSITY_PCT = 100;

  void begin(int motor_pin = DEFAULT_MOTOR_PIN);

  // Starts pattern_id at intensity_pct (0..100, already scaled by the platform).
  // ASSUMPTION (IF-01 duration_ms "total length"): duration_ms caps the pattern;
  // 0 plays the full pattern shape.
  // A new call replaces the pattern that is playing. Unknown ids are ignored.
  void play_pattern(uint8_t pattern_id, uint8_t intensity_pct, uint16_t duration_ms);

  // Advances the running pattern; call every loop() pass.
  void update(uint32_t now_ms);

  void stop();
  bool isPlaying() const { return playing_; }

 private:
  struct PatternShape {
    uint16_t pulse_ms;
    uint8_t pulse_count;
  };

  static bool findShape(uint8_t pattern_id, PatternShape& out);
  void startPulse(uint32_t now_ms);
  void setMotorDuty(uint8_t intensity_pct);

  int motor_pin_ = DEFAULT_MOTOR_PIN;
  bool playing_ = false;
  bool motor_on_ = false;
  PatternShape shape_{};
  uint8_t pattern_id_ = 0;
  uint8_t intensity_pct_ = 0;
  uint8_t pulses_left_ = 0;
  uint32_t pattern_start_ms_ = 0;
  uint32_t step_start_ms_ = 0;
  uint16_t cap_ms_ = 0;
};

}  // namespace ondos
