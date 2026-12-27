#pragma once
#include <Arduino.h>

#include "../../../shared/firmware/include/ondos_packets.h"
#include "SafetyManager.h"

namespace ondos {

struct PlatformSettings {
  float max_tilt_deg = 12.0f;
  float max_tilt_speed_deg_s = 60.0f;
  float glove_gain = 1.0f;
  float glove_deadzone_deg = 1.5f;
};

// Turns the source chosen by SafetyManager into the tilt for MotorController:
// glove gain and deadzone, angle and speed limits. Also reads the mode button
// and drives the mode LED. The safety rules are only in SafetyManager.
class PlatformController {
 public:
  static constexpr int MODE_BUTTON_PIN = 6;
  static constexpr int MODE_LED_PIN = 7;

  // Physical hardware upper bounds owned by Module A (IF-02)
  // ASSUMPTION (IF-02): Hardware upper bounds are not fixed in the spec yet.
  static constexpr float HW_MAX_TILT_DEG = 15.0f;
  static constexpr float HW_MAX_TILT_SPEED_DEG_S = 120.0f;
  // ASSUMPTION: not in the spec. From HW_MAX_TILT_DEG to below 1 degree takes 0.7 s,
  // which leaves 0.3 s of the 1 s in A-R5 for the servos.
  static constexpr float MIN_TILT_SPEED_DEG_S = 20.0f;

  // Left-header pins: GPIO 6 = Mode Button (INPUT_PULLUP), GPIO 7 = Mode LED
  void begin(int mode_button_pin = MODE_BUTTON_PIN, int mode_led_pin = MODE_LED_PIN);

  // Sets laptop target tilt (AI or PID mode). SafetyManager checks how old it is.
  void setTargetTilt(float target_x_deg, float target_y_deg);

  // Reads the mode button. Call before SafetyManager::update(), which needs the short press.
  void updateMode(uint32_t now_ms);

  // Main control step: moves the applied tilt towards the source chosen by SafetyManager.
  void update(const SafetyManager::Output& safety, uint32_t now_ms);

  // --- Inputs fed by SerialHandler / GloveHandler ---
  void onGloveData(float hand_tilt_x_deg, float hand_tilt_y_deg);
  void onSettings(const serial::Settings& settings);

  // calibrate_glove command or long press; ignored in playing (IF-02).
  void requestGloveCalibration();

  // --- Outputs read by MotorController, SerialHandler, and GloveHandler ---
  float getAppliedTiltX() const { return applied_tilt_x_deg_; }
  float getAppliedTiltY() const { return applied_tilt_y_deg_; }
  uint32_t getModeButtonPresses() const { return mode_button_presses_; }
  uint8_t getCalibrateRequest() const { return calibrate_request_; }
  const PlatformSettings& getSettings() const { return settings_; }

 private:
  void pollModeButton(uint32_t now_ms);
  void updateModeLed(uint32_t now_ms);
  bool mustLevelAtOnce() const;
  float applyDeadzoneAndGain(float raw_deg) const;
  float clampTilt(float deg) const;
  float slewLimit(float current_deg, float target_deg, float max_step_deg) const;

  int button_pin_ = MODE_BUTTON_PIN;
  int led_pin_ = MODE_LED_PIN;

  PlatformSettings settings_{};

  SafetyManager::Output safety_{};  // decision of the last update()

  bool has_updated_ = false;
  uint32_t last_update_ms_ = 0;

  // Button debounce & press detection
  bool last_button_reading_ = true;
  bool stable_button_state_ = true;
  uint32_t last_debounce_ms_ = 0;
  uint32_t button_press_start_ms_ = 0;
  bool long_press_handled_ = false;
  uint32_t mode_button_presses_ = 0;
  uint8_t calibrate_request_ = 0;

  // Raw and applied tilt targets (degrees)
  float raw_laptop_target_x_deg_ = 0.0f;
  float raw_laptop_target_y_deg_ = 0.0f;
  float raw_glove_x_deg_ = 0.0f;
  float raw_glove_y_deg_ = 0.0f;
  float smooth_glove_x_deg_ = 0.0f;  // low-pass of the raw hand tilt, against shaking
  float smooth_glove_y_deg_ = 0.0f;
  float applied_tilt_x_deg_ = 0.0f;
  float applied_tilt_y_deg_ = 0.0f;
  
  static constexpr uint32_t DEBOUNCE_MS = 30;
  static constexpr uint32_t LONG_PRESS_MS = 3000;
  static constexpr uint32_t MAX_DT_MS = 200;
  static constexpr float DEFAULT_DT_S = 0.02f;
  static constexpr float MS_TO_S = 1e-3f;
  static constexpr float GLOVE_SMOOTHING_S = 0.15f;  // time constant; larger = calmer but slower
  static constexpr uint32_t AI_LED_HALF_PERIOD_MS = 250;
  static constexpr uint32_t SIMPLE_LED_HALF_PERIOD_MS = 100;
};

}  // namespace ondos
