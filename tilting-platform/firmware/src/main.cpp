#include <Arduino.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <math.h>
#include <string.h>

#include "../../../shared/firmware/include/ondos_packets.h"
#include "IMUHandler.h"
#include "MotorController.h"
#include "PlatformController.h"
#include "SafetyManager.h"
#include "serial_handler.h"

namespace {

constexpr uint32_t SERIAL_BAUD = 921600;

// NO contact of the E-stop button, to GND; the NC contact cuts the servo power.
// ASSUMPTION: GPIO 10, the wiring is not fixed yet. It is free of the servos
// (4/5), the mode button and LED (6/7) and the IMU (8/9).
constexpr uint8_t E_STOP_PIN = 10;
constexpr uint32_t E_STOP_DEBOUNCE_MS = 20;

// ASSUMPTION: not in the spec. The ESP32 restarts when loop() stops this long.
constexpr uint32_t HW_WATCHDOG_TIMEOUT_MS = 1000;

constexpr uint32_t PLATFORM_STATE_PERIOD_MS = 20;  // 50 Hz (A-R4)
constexpr uint32_t IMU_READ_PERIOD_MS = 20;        // IMUHandler's filter default
constexpr float LEVEL_TILT_DEG = 1.0f;             // "level" in A-R5

}  // namespace

SerialHandler serialHandler(Serial);
ondos::SafetyManager safety;
ondos::PlatformController platform;
ondos::MotorController motors;
ondos::IMUHandler imu;
ondos::serial::PlatformState platformState{};
ondos::serial::Warning warning{};
bool hasWarning = false;
uint32_t lastPlatformStateMs = 0;
uint32_t lastImuReadMs = 0;

bool isEStopPressed = false;  // debounced
bool lastEStopReading = false;
uint32_t eStopReadingSinceMs = 0;

bool wasResetByWatchdog() {
  switch (esp_reset_reason()) {
    case ESP_RST_TASK_WDT:
    case ESP_RST_INT_WDT:
    case ESP_RST_WDT:
      return true;
    default:
      return false;
  }
}

void startHardwareWatchdog() {
  esp_task_wdt_config_t config = {};
  config.timeout_ms = HW_WATCHDOG_TIMEOUT_MS;
  config.trigger_panic = true;
  // The Arduino core may have started the task watchdog already.
  if (esp_task_wdt_init(&config) == ESP_ERR_INVALID_STATE) {
    esp_task_wdt_reconfigure(&config);
  }
  esp_task_wdt_add(nullptr);  // watch the loop task
}

bool readEStopPin() { return digitalRead(E_STOP_PIN) == LOW; }

void updateEStopButton(uint32_t now) {
  const bool reading = readEStopPin();
  if (reading != lastEStopReading) {
    lastEStopReading = reading;
    eStopReadingSinceMs = now;
  }
  if (now - eStopReadingSinceMs >= E_STOP_DEBOUNCE_MS) {
    isEStopPressed = reading;
  }
  safety.setEStopButton(isEStopPressed);
}

void updateModeButton(uint32_t now) {
  const uint32_t pressesBefore = platform.getModeButtonPresses();
  platform.updateMode(now);
  if (platform.getModeButtonPresses() != pressesBefore) {
    safety.onShortPress(now);
  }
}

void updateImu(uint32_t now) {
  if (now - lastImuReadMs < IMU_READ_PERIOD_MS) {
    return;
  }
  lastImuReadMs = now;

  const bool isRead = imu.readIMU();
  const ondos::PlateTilt tilt = imu.getTilt();
  safety.setImuFault(imu.hasFault());
  safety.setPlateLevel(isRead && fabsf(tilt.tilt_x_deg) < LEVEL_TILT_DEG &&
                       fabsf(tilt.tilt_y_deg) < LEVEL_TILT_DEG);
}

void handleTargetTilt(const uint8_t* payload, uint32_t now) {
  ondos::serial::TargetTilt target;
  memcpy(&target, payload, sizeof(target));
  if (safety.onTargetTilt(target.target_tilt_x_deg, target.target_tilt_y_deg, now)) {
    platform.setTargetTilt(target.target_tilt_x_deg, target.target_tilt_y_deg);
  }
}

void handleCommand(const uint8_t* payload) {
  ondos::serial::Command command;
  memcpy(&command, payload, sizeof(command));
  if (command.cmd == static_cast<uint8_t>(ondos::SerialCommand::CalibrateGlove)) {
    platform.requestGloveCalibration();
    return;
  }
  safety.onCommand(command.cmd);
}

void handleIncomingPacket(const uint8_t* payload, uint32_t now) {
  switch (payload[0]) {
    case ondos::serial::MSG_HOST_STATE: {
      ondos::serial::HostState hostState;
      memcpy(&hostState, payload, sizeof(hostState));
      safety.onHostState(hostState.state, hostState.mode, now);
      break;
    }
    case ondos::serial::MSG_TARGET_TILT:
      handleTargetTilt(payload, now);
      break;
    case ondos::serial::MSG_WARNING:
      memcpy(&warning, payload, sizeof(warning));
      hasWarning = true;
      break;
    case ondos::serial::MSG_SETTINGS: {
      ondos::serial::Settings settings;
      memcpy(&settings, payload, sizeof(settings));
      platform.onSettings(settings);
      break;
    }
    case ondos::serial::MSG_COMMAND:
      handleCommand(payload);
      break;
    default:
      break;
  }
}

void readSerialFrames() {
  uint8_t payload[SerialHandler::MAX_PAYLOAD_SIZE];
  size_t payloadSize = 0;
  for (;;) {
    const SerialHandler::ReceiveResult result =
        serialHandler.receiveMessage(payload, sizeof(payload), payloadSize);
    if (result == SerialHandler::ReceiveResult::NoFrame) {
      return;
    }
    if (result == SerialHandler::ReceiveResult::FrameReady) {
      handleIncomingPacket(payload, millis());
    }
  }
}

void sendPlatformState(const ondos::SafetyManager::Output& decision, uint32_t now) {
  if (now - lastPlatformStateMs < PLATFORM_STATE_PERIOD_MS) {
    return;
  }
  lastPlatformStateMs += PLATFORM_STATE_PERIOD_MS;
  if (now - lastPlatformStateMs >= PLATFORM_STATE_PERIOD_MS) {
    lastPlatformStateMs = now;
  }

  const ondos::PlateTilt tilt = imu.getTilt();
  platformState.tilt_x_deg = tilt.tilt_x_deg;
  platformState.tilt_y_deg = tilt.tilt_y_deg;
  platformState.applied_tilt_x_deg = platform.getAppliedTiltX();
  platformState.applied_tilt_y_deg = platform.getAppliedTiltY();
  platformState.source = static_cast<uint8_t>(decision.source);
  platformState.mode = static_cast<uint8_t>(decision.mode);
  platformState.mode_button_presses = platform.getModeButtonPresses();
  platformState.is_e_stop = decision.is_e_stop ? 1 : 0;
  platformState.is_laptop_connected = decision.is_laptop_connected ? 1 : 0;
  platformState.fault = static_cast<uint8_t>(decision.fault);
  serialHandler.sendFrame(reinterpret_cast<const uint8_t*>(&platformState),
                          sizeof(platformState));
}

void setup() {
  Serial.begin(SERIAL_BAUD);
  // A USB write waits when the laptop stops reading, long enough to trip the
  // watchdog. Never wait: the bridge rejects a cut-off frame by its CRC.
  Serial.setTxTimeoutMs(0);

  pinMode(E_STOP_PIN, INPUT_PULLUP);
  platform.begin();
  // A failed begin() is reported by the first loop as fault = motor / imu.
  motors.begin();
  imu.begin();

  const uint32_t now = millis();
  lastPlatformStateMs = now;
  eStopReadingSinceMs = now;
  isEStopPressed = lastEStopReading = readEStopPin();  // may be pressed at power-on
  safety.begin(now, wasResetByWatchdog());
  startHardwareWatchdog();
}

void loop() {
  esp_task_wdt_reset();
  safety.checkWatchdog(millis());

  readSerialFrames();
  const uint32_t now = millis();
  updateEStopButton(now);
  updateModeButton(now);
  updateImu(now);
  // TODO(GloveHandler): pass its data to platform.onGloveData() and
  // safety.setGloveConnected(); until then the glove is never followed.

  const ondos::SafetyManager::Output decision = safety.update(now);
  platform.update(decision, now);
  safety.setMotorFault(
      !motors.setMotorOutput(platform.getAppliedTiltX(), platform.getAppliedTiltY()));

  sendPlatformState(decision, now);
}
