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
constexpr uint16_t FIRMWARE_VERSION = 1;
constexpr uint8_t DEFAULT_BATTERY_PCT = 100;
constexpr uint8_t CAL_HAPTIC_INTENSITY_PCT = 80;
constexpr uint16_t FULL_PATTERN_DURATION_MS = 0;

ondos::ImuFilter imu;
ondos::EspNowLink glove_link;
ondos::HapticController haptic;

bool was_calibrating = false;
bool vibration_enabled = true;
bool last_btn_reading = HIGH;
bool stable_btn_state = HIGH;
uint32_t last_btn_change_ms = 0;
}  // namespace

void setup() {
  Serial.begin(SERIAL_BAUD_RATE);
  pinMode(CAL_BUTTON_PIN, INPUT_PULLUP);

  haptic.begin(ondos::HapticController::DEFAULT_MOTOR_PIN);

  if (!imu.begin(I2C_SDA_PIN, I2C_SCL_PIN)) {
    Serial.println("ERR: ImuFilter::begin() failed");
  } else {
    imu.startCalibration();
  }

  glove_link.setStatus(DEFAULT_BATTERY_PCT, FIRMWARE_VERSION);
  if (!glove_link.begin(ondos::PLATFORM_MAC)) {
    Serial.println("ERR: EspNowLink::begin() failed");
  }
}

void loop() {
  const uint32_t now_ms = millis();

  // Non-blocking haptic pulse update on every loop iteration
  haptic.update(now_ms);

  // Debounced calibration button on GPIO5 (active-low)
  const bool reading = digitalRead(CAL_BUTTON_PIN);
  if (reading != last_btn_reading) {
    last_btn_change_ms = now_ms;
    last_btn_reading = reading;
  }
  if ((now_ms - last_btn_change_ms) >= BUTTON_DEBOUNCE_MS && reading != stable_btn_state) {
    stable_btn_state = reading;
    if (stable_btn_state == LOW && !imu.isCalibrating()) {
      imu.startCalibration();
    }
  }

  // Update IMU filter and trigger calibration-complete haptic only when calibration succeeds
  imu.update();
  const bool calibrating_now = imu.isCalibrating();
  if (was_calibrating && !calibrating_now && imu.lastCalibrationSucceeded() && vibration_enabled) {
    haptic.play_pattern(static_cast<uint8_t>(ondos::HapticPattern::Calibrated),
                        CAL_HAPTIC_INTENSITY_PCT, FULL_PATTERN_DURATION_MS);
  }
  was_calibrating = calibrating_now;

  // Run ESP-NOW 50 Hz GloveData, 1 Hz GloveStatus, and 1 s disconnect watchdog
  glove_link.update(now_ms, imu.getSample());

  // Apply GameInfo updates (vibration enable flag and remote calibration request)
  ondos::espnow::GameInfo game_info{};
  if (glove_link.consumeGameInfo(game_info)) {
    vibration_enabled = (game_info.is_vibration_enabled != 0);
    if (game_info.calibrate_request != 0 && !imu.isCalibrating()) {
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
