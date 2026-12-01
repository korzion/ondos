#include <Arduino.h>
#include <cstdint>

#include "EspNowLink.h"
#include "HapticController.h"
#include "ImuFilter.h"
#include "ondos_packets.h"
#include "ondos_pairing.h"

namespace {
constexpr int I2C_SDA_PIN = 8;
constexpr int I2C_SCL_PIN = 9;
constexpr int CAL_BUTTON_PIN = 5;
constexpr uint32_t SERIAL_BAUD_RATE = 115200;
constexpr uint32_t BUTTON_DEBOUNCE_MS = 50;
// ASSUMPTION (B-R3 / #36): wait 750 ms after button release before starting calibration so the hand settles.
constexpr uint32_t CAL_RELEASE_DELAY_MS = 750;
constexpr uint16_t FIRMWARE_VERSION = 1;
// ASSUMPTION (B.5): the glove does not measure its battery yet, so GloveStatus always reports 100 %.
constexpr uint8_t DEFAULT_BATTERY_PCT = 100;
constexpr uint8_t CAL_HAPTIC_INTENSITY_PCT = 80;
constexpr uint16_t FULL_PATTERN_DURATION_MS = 0;

ondos::ImuFilter imu;
ondos::EspNowLink glove_link;
ondos::HapticController haptic;

bool imu_ok = false;
bool was_imu_fault = false;
bool was_calibrating = false;
bool vibration_enabled = true;
bool last_btn_reading = HIGH;
bool stable_btn_state = HIGH;
uint32_t last_btn_change_ms = 0;
bool button_cal_pending = false;
uint32_t button_cal_start_ms = 0;
bool has_calibrate_request = false;
uint8_t last_calibrate_request = 0;

// IF-01: calibrate_request is a counter and the glove calibrates whenever it changes.
// ASSUMPTION (IF-01 calibrate_request): the first GameInfo after start only sets the reference (the glove already
// calibrates in setup()), and a change to 0 does not calibrate: the receiver board drops its request back to 0
// after 1 s, and the counter reaches 0 again only when it wraps.
bool isNewCalibrateRequest(uint8_t calibrate_request) {
  const bool is_new = has_calibrate_request && calibrate_request != last_calibrate_request && calibrate_request != 0;
  has_calibrate_request = true;
  last_calibrate_request = calibrate_request;
  return is_new;
}
}  // namespace

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
  pinMode(CAL_BUTTON_PIN, INPUT_PULLUP);
  // ASSUMPTION (B.8): on-board LED on ESP32-C3 Super Mini shares GPIO8 with I2C SDA, so it is not driven as an LED.

  haptic.begin(ondos::HapticController::DEFAULT_MOTOR_PIN);

  imu_ok = imu.begin(I2C_SDA_PIN, I2C_SCL_PIN);
  if (!imu_ok) {
    Serial.println("ERR: ImuFilter::begin() failed");
    // B.8 / IF-01: play a long pulse to signal an IMU fault.
    haptic.play_pattern(ondos::HapticController::PATTERN_DISCONNECTED,
                        ondos::HapticController::DISCONNECTED_INTENSITY_PCT,
                        FULL_PATTERN_DURATION_MS);
  } else {
    imu.startCalibration();
  }

  glove_link.setStatus(DEFAULT_BATTERY_PCT, FIRMWARE_VERSION);
  if (!glove_link.begin(ondos::PLATFORM_MAC)) {
#ifdef ONDOS_B_T1_LOG
    Serial.println(ondos::BT1_ERROR_ESP_NOW_INIT);  // the line the B-T1 script reads (Bt1Log.h)
#else
    Serial.println("ERR: EspNowLink::begin() failed");
#endif
  }
}

void loop() {
  const uint32_t now_ms = millis();

  // Non-blocking haptic pulse update on every loop iteration
  haptic.update(now_ms);

  // Debounced calibration button on GPIO5 (active-low): schedule calibration after release
  const bool reading = digitalRead(CAL_BUTTON_PIN);
  if (reading != last_btn_reading) {
    last_btn_change_ms = now_ms;
    last_btn_reading = reading;
  }
  if ((now_ms - last_btn_change_ms) >= BUTTON_DEBOUNCE_MS && reading != stable_btn_state) {
    const bool prev_state = stable_btn_state;
    stable_btn_state = reading;
    if (prev_state == LOW && stable_btn_state == HIGH && imu_ok && !imu.isCalibrating()) {
      button_cal_pending = true;
      button_cal_start_ms = now_ms + CAL_RELEASE_DELAY_MS;
    }
  }
  if (button_cal_pending && static_cast<int32_t>(now_ms - button_cal_start_ms) >= 0) {
    button_cal_pending = false;
    if (imu_ok && !imu.isCalibrating()) {
      imu.startCalibration();
    }
  }

  // Update IMU filter, signal runtime I2C faults, and play calibration-complete haptic
  if (imu_ok) {
    imu.update();

    // B.8 / IF-01: play one long pulse on a runtime IMU fault (even if vibration is disabled).
    const bool imu_fault_now = imu.hasFault();
    if (!was_imu_fault && imu_fault_now) {
      haptic.play_pattern(ondos::HapticController::PATTERN_DISCONNECTED,
                          ondos::HapticController::DISCONNECTED_INTENSITY_PCT,
                          FULL_PATTERN_DURATION_MS);
    }
    was_imu_fault = imu_fault_now;

    const bool calibrating_now = imu.isCalibrating();
    if (was_calibrating && !calibrating_now && imu.lastCalibrationSucceeded() && vibration_enabled) {
      haptic.play_pattern(static_cast<uint8_t>(ondos::HapticPattern::Calibrated),
                          CAL_HAPTIC_INTENSITY_PCT, FULL_PATTERN_DURATION_MS);
    }
    was_calibrating = calibrating_now;
  }

  // Run ESP-NOW 50 Hz GloveData, 1 Hz GloveStatus, and 1 s disconnect watchdog
  glove_link.update(now_ms, imu.getSample());

  // Apply GameInfo updates (vibration enable flag and remote calibration request)
  ondos::espnow::GameInfo game_info{};
  if (glove_link.consumeGameInfo(game_info)) {
    vibration_enabled = (game_info.is_vibration_enabled != 0);
    if (isNewCalibrateRequest(game_info.calibrate_request) && imu_ok && !imu.isCalibrating()) {
      imu.startCalibration();
    }
  }

  // Log Haptic arrival time and play requested pattern if vibration is enabled
  ondos::espnow::Haptic haptic_pkt{};
  uint32_t haptic_rx_us = 0;
  if (glove_link.consumeHaptic(haptic_pkt, &haptic_rx_us)) {
    Serial.printf("haptic_rx,%u,%lu\n", haptic_pkt.pattern_id,
                  static_cast<unsigned long>(haptic_rx_us));
    if (vibration_enabled) {
      haptic.play_pattern(haptic_pkt.pattern_id, haptic_pkt.intensity_pct, haptic_pkt.duration_ms);
    }
  }

  // Trigger disconnected pattern when GameInfo stream is lost for > 1 s
  if (glove_link.consumeDisconnectEvent()) {
    haptic.play_pattern(ondos::HapticController::PATTERN_DISCONNECTED,
                        ondos::HapticController::DISCONNECTED_INTENSITY_PCT,
                        FULL_PATTERN_DURATION_MS);
  }
}
