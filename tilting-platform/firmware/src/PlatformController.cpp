#include "PlatformController.h"
#include <cmath>

namespace ondos {

void PlatformController::begin(int mode_button_pin, int mode_led_pin) {
  button_pin_ = mode_button_pin;
  led_pin_ = mode_led_pin;

  if (button_pin_ >= 0) {
    pinMode(button_pin_, INPUT_PULLUP);
  }
  if (led_pin_ >= 0) {
    pinMode(led_pin_, OUTPUT);
    digitalWrite(led_pin_, LOW);
  }

  safety_ = SafetyManager::Output{};
  has_updated_ = false;
}

void PlatformController::setTargetTilt(float target_x_deg, float target_y_deg) {
  if (!std::isfinite(target_x_deg) || !std::isfinite(target_y_deg)) {
    return;
  }
  raw_laptop_target_x_deg_ = target_x_deg;
  raw_laptop_target_y_deg_ = target_y_deg;
}

void PlatformController::onGloveData(float hand_tilt_x_deg, float hand_tilt_y_deg) {
  if (!std::isfinite(hand_tilt_x_deg) || !std::isfinite(hand_tilt_y_deg)) {
    return;
  }
  raw_glove_x_deg_ = hand_tilt_x_deg;
  raw_glove_y_deg_ = hand_tilt_y_deg;
}

void PlatformController::onSettings(const serial::Settings& settings) {
  if (std::isfinite(settings.max_tilt_deg) && settings.max_tilt_deg >= 0.0f) {
    settings_.max_tilt_deg =
        (settings.max_tilt_deg > HW_MAX_TILT_DEG) ? HW_MAX_TILT_DEG : settings.max_tilt_deg;
  }
  if (std::isfinite(settings.max_tilt_speed_deg_s) && settings.max_tilt_speed_deg_s > 0.0f) {
    settings_.max_tilt_speed_deg_s = std::fmin(
        HW_MAX_TILT_SPEED_DEG_S, std::fmax(MIN_TILT_SPEED_DEG_S, settings.max_tilt_speed_deg_s));
  }
  if (std::isfinite(settings.glove_gain) && settings.glove_gain >= 0.0f) {
    settings_.glove_gain = settings.glove_gain;
  }
  if (std::isfinite(settings.glove_deadzone_deg) && settings.glove_deadzone_deg >= 0.0f) {
    settings_.glove_deadzone_deg = settings.glove_deadzone_deg;
  }
}

void PlatformController::requestGloveCalibration() {
  if (safety_.state != State::Playing) {
    ++calibrate_request_;
  }
}

bool PlatformController::mustLevelAtOnce() const {
  return safety_.is_e_stop || safety_.fault != Fault::None;
}

void PlatformController::pollModeButton(uint32_t now_ms) {
  if (button_pin_ < 0) return;

  bool reading = (digitalRead(button_pin_) == HIGH);
  if (reading != last_button_reading_) {
    last_debounce_ms_ = now_ms;
    last_button_reading_ = reading;
  }

  if ((now_ms - last_debounce_ms_) < DEBOUNCE_MS) {
    return;
  }

  if (reading != stable_button_state_) {
    stable_button_state_ = reading;

    if (!stable_button_state_) {
      // Button pressed (active LOW)
      button_press_start_ms_ = now_ms;
      long_press_handled_ = false;
    } else {
      // Button released
      if (!long_press_handled_) {
        // Short press (IF-02): counted for GameManager and SafetyManager
        ++mode_button_presses_;
      }
    }
  }

  // Check 3-second long press while held down (IF-02: ignored in playing)
  if (!stable_button_state_ && !long_press_handled_) {
    if ((now_ms - button_press_start_ms_) >= LONG_PRESS_MS) {
      long_press_handled_ = true;
      requestGloveCalibration();
    }
  }
}

void PlatformController::updateMode(uint32_t now_ms) { pollModeButton(now_ms); }

float PlatformController::applyDeadzoneAndGain(float raw_deg) const {
  const float dz_deg = settings_.glove_deadzone_deg;
  if (std::fabs(raw_deg) <= dz_deg) {
    return 0.0f;
  }
  const float shifted_deg = (raw_deg > 0.0f) ? (raw_deg - dz_deg) : (raw_deg + dz_deg);
  return shifted_deg * settings_.glove_gain;
}

float PlatformController::clampTilt(float deg) const {
  const float limit_deg = settings_.max_tilt_deg;
  if (deg > limit_deg) return limit_deg;
  if (deg < -limit_deg) return -limit_deg;
  return deg;
}

float PlatformController::slewLimit(float current_deg, float target_deg, float max_step_deg) const {
  const float diff_deg = target_deg - current_deg;
  if (diff_deg > max_step_deg) return current_deg + max_step_deg;
  if (diff_deg < -max_step_deg) return current_deg - max_step_deg;
  return target_deg;
}

void PlatformController::update(const SafetyManager::Output& safety, uint32_t now_ms) {
  safety_ = safety;

  float dt_s = 0.0f;
  if (has_updated_) {
    const uint32_t delta_ms = now_ms - last_update_ms_;
    if (delta_ms == 0) {
      dt_s = 0.0f;
    } else if (delta_ms <= MAX_DT_MS) {
      dt_s = static_cast<float>(delta_ms) * MS_TO_S;
    } else {
      dt_s = DEFAULT_DT_S;
    }
  }
  has_updated_ = true;
  last_update_ms_ = now_ms;

  // Runs in every state, so the filtered value is current when the glove takes over.
  const float glove_weight = dt_s / (GLOVE_SMOOTHING_S + dt_s);
  smooth_glove_x_deg_ += glove_weight * (raw_glove_x_deg_ - smooth_glove_x_deg_);
  smooth_glove_y_deg_ += glove_weight * (raw_glove_y_deg_ - smooth_glove_y_deg_);

  // Immediate zero on E-stop or active fault (IF-02 / A.8)
  if (mustLevelAtOnce()) {
    applied_tilt_x_deg_ = 0.0f;
    applied_tilt_y_deg_ = 0.0f;
    updateModeLed(now_ms);
    return;
  }

  float desired_x_deg = 0.0f;
  float desired_y_deg = 0.0f;
  switch (safety_.source) {
    case PlatformSource::Glove:
      desired_x_deg = applyDeadzoneAndGain(smooth_glove_x_deg_);
      desired_y_deg = applyDeadzoneAndGain(smooth_glove_y_deg_);
      break;
    case PlatformSource::Ai:
    case PlatformSource::Simple:
      desired_x_deg = raw_laptop_target_x_deg_;
      desired_y_deg = raw_laptop_target_y_deg_;
      break;
    case PlatformSource::None:
      break;
  }

  desired_x_deg = clampTilt(desired_x_deg);
  desired_y_deg = clampTilt(desired_y_deg);

  const float max_step_deg = settings_.max_tilt_speed_deg_s * dt_s;
  applied_tilt_x_deg_ = slewLimit(applied_tilt_x_deg_, desired_x_deg, max_step_deg);
  applied_tilt_y_deg_ = slewLimit(applied_tilt_y_deg_, desired_y_deg, max_step_deg);

  updateModeLed(now_ms);
}

void PlatformController::updateModeLed(uint32_t now_ms) {
  if (led_pin_ < 0) return;

  if (mustLevelAtOnce()) {
    digitalWrite(led_pin_, LOW);
    return;
  }

  switch (safety_.mode) {
    case Mode::Glove:
      digitalWrite(led_pin_, HIGH);
      break;
    case Mode::Ai:
      // Slow blink (2 Hz)
      digitalWrite(led_pin_, ((now_ms / AI_LED_HALF_PERIOD_MS) % 2 == 0) ? HIGH : LOW);
      break;
    case Mode::Simple:
      // Fast blink (5 Hz)
      digitalWrite(led_pin_, ((now_ms / SIMPLE_LED_HALF_PERIOD_MS) % 2 == 0) ? HIGH : LOW);
      break;
  }
}

}  // namespace ondos
