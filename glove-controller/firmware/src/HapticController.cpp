#include "HapticController.h"

namespace ondos {

namespace {
// ASSUMPTION (IF-01 "shapes are tuned in tests"): short 100 ms, medium 300 ms,
// long 1000 ms, 100 ms off between pulses. Tune these after B-T2.
constexpr uint16_t SHORT_PULSE_MS = 100;
constexpr uint16_t MEDIUM_PULSE_MS = 300;
constexpr uint16_t LONG_PULSE_MS = 1000;
constexpr uint16_t PULSE_GAP_MS = 100;

// analogWrite() uses 8-bit duty by default on the ESP32 Arduino core.
// ASSUMPTION (#38): coin motor barely spins below ~47 % duty, so non-zero intensities map to [120..255].
constexpr uint32_t MIN_ACTIVE_DUTY = 120;
constexpr uint32_t MAX_DUTY = 255;
}  // namespace

void HapticController::begin(int motor_pin) {
  motor_pin_ = motor_pin;
  pinMode(motor_pin_, OUTPUT);
  stop();
}

bool HapticController::findShape(uint8_t pattern_id, PatternShape& out) {
  switch (pattern_id) {
    case static_cast<uint8_t>(HapticPattern::NotMoving):
      out = {SHORT_PULSE_MS, 2};
      return true;
    case static_cast<uint8_t>(HapticPattern::AwayFromExit):
      out = {MEDIUM_PULSE_MS, 1};
      return true;
    case static_cast<uint8_t>(HapticPattern::ModeChanged):
      out = {SHORT_PULSE_MS, 3};
      return true;
    case static_cast<uint8_t>(HapticPattern::Calibrated):
      out = {SHORT_PULSE_MS, 1};
      return true;
    case PATTERN_DISCONNECTED:
      out = {LONG_PULSE_MS, 1};
      return true;
    default:
      return false;
  }
}

void HapticController::play_pattern(uint8_t pattern_id, uint8_t intensity_pct,
                                    uint16_t duration_ms) {
  PatternShape shape{};
  if (!findShape(pattern_id, shape)) {
    return;
  }
  if (intensity_pct == 0) {
    // Nothing to feel; skip so no motor_on line is logged for a motor that stays off.
    return;
  }

  shape_ = shape;
  pattern_id_ = pattern_id;
  intensity_pct_ = min(intensity_pct, MAX_INTENSITY_PCT);
  cap_ms_ = duration_ms;
  pulses_left_ = shape_.pulse_count;
  playing_ = true;

  const uint32_t now_ms = millis();
  pattern_start_ms_ = now_ms;
  startPulse(now_ms);
  // B-R2 / B-T2: motor-on time, compared with EspNowLink's haptic_rx time.
  Serial.printf("motor_on,%u,%lu\n", pattern_id_, static_cast<unsigned long>(micros()));
}

void HapticController::update(uint32_t now_ms) {
  if (!playing_) {
    return;
  }
  if (cap_ms_ > 0 && now_ms - pattern_start_ms_ >= cap_ms_) {
    stop();
    return;
  }

  const uint32_t elapsed_ms = now_ms - step_start_ms_;
  if (motor_on_) {
    if (elapsed_ms < shape_.pulse_ms) {
      return;
    }
    if (pulses_left_ == 0) {
      stop();
      return;
    }
    setMotorDuty(0);
    motor_on_ = false;
    step_start_ms_ = now_ms;
    return;
  }

  if (elapsed_ms >= PULSE_GAP_MS) {
    startPulse(now_ms);
  }
}

void HapticController::stop() {
  setMotorDuty(0);
  motor_on_ = false;
  playing_ = false;
  pulses_left_ = 0;
}

void HapticController::startPulse(uint32_t now_ms) {
  setMotorDuty(intensity_pct_);
  motor_on_ = true;
  step_start_ms_ = now_ms;
  --pulses_left_;
}

void HapticController::setMotorDuty(uint8_t intensity_pct) {
  if (intensity_pct == 0) {
    analogWrite(motor_pin_, 0);
    return;
  }
  const uint32_t duty =
      MIN_ACTIVE_DUTY + (static_cast<uint32_t>(intensity_pct) * (MAX_DUTY - MIN_ACTIVE_DUTY)) / MAX_INTENSITY_PCT;
  analogWrite(motor_pin_, static_cast<int>(duty));
}

}  // namespace ondos
