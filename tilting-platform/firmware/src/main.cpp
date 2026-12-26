#include <Arduino.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_task_wdt.h>
#include <string.h>

#include "../../../shared/firmware/include/ondos_packets.h"
#include "GloveHandler.h"
#include "IMUHandler.h"
#ifdef ONDOS_ENABLE_LED_PANEL
#include "LedPanel.h"
#endif
#include "MotorController.h"
#include "PlatformController.h"
#include "SafetyManager.h"
#include "serial_handler.h"

namespace {

constexpr uint32_t SERIAL_BAUD = 921600;

// NO contact of the E-stop button, to GND. The NC contact cuts the servo power
// without software.
constexpr uint8_t E_STOP_PIN = 10;
// HIGH = servo power on (through Q2 and the P-MOSFET Q1), in series with the NC
// contact. R4 keeps it off while the ESP32 restarts.
constexpr uint8_t SERVO_POWER_PIN = 11;
constexpr uint32_t E_STOP_DEBOUNCE_MS = 20;

// ASSUMPTION: bench values, not in the spec. Servo pulse per degree of plate tilt, from
// the IMU on 25 Dec 2026: the plate moved about 0.0066 (x) and 0.0087 (y) degrees per us.
constexpr float SERVO_X_US_PER_PLATE_DEG = 130.0f;
constexpr float SERVO_Y_US_PER_PLATE_DEG = 110.0f;
// Largest pulse change from the neutral 1500 us. The y side is smaller: its arm travel
// ends at the marker towers.
constexpr uint32_t SERVO_X_PULSE_RANGE_US = 750;
constexpr uint32_t SERVO_Y_PULSE_RANGE_US = 650;

// ASSUMPTION: not in the spec. The ESP32 restarts when loop() stops this long.
constexpr uint32_t HW_WATCHDOG_TIMEOUT_MS = 1000;
constexpr uint32_t WATCHED_IDLE_CORES = 1 << 0;  // same as the Arduino default

constexpr uint32_t PLATFORM_STATE_PERIOD_MS = 20;  // 50 Hz (A-R4)
constexpr uint32_t GLOVE_STATUS_PERIOD_MS = 1000;   // 1 Hz (IF-02)
constexpr uint32_t IMU_READ_PERIOD_MS = 20;         // IMUHandler's filter default
constexpr int8_t INJECTED_GLOVE_RSSI_DBM = -50;
constexpr uint8_t DEFAULT_VIBRATION_INTENSITY_PCT = 100;
constexpr uint8_t FULL_HAPTIC_INTENSITY_PCT = 100;
constexpr uint16_t FULL_PATTERN_DURATION_MS = 0;  // 0 = play full pattern on glove

// ASSUMPTION: not in the spec. The servo power is on this long before the IMU
// is calibrated. 10 samples take about 60 ms, less than LOOP_STALL_MS.
constexpr uint32_t LEVEL_SETTLE_MS = 1000;
constexpr uint16_t IMU_CALIBRATION_SAMPLES = 10;

// savedEStop = this marker (any value that is unlikely at power-on) + the flags.
constexpr uint32_t E_STOP_SAVED = 0x45535400;
constexpr uint32_t E_STOP_SAVED_BUTTON = 1 << 0;
constexpr uint32_t E_STOP_SAVED_SOFTWARE = 1 << 1;
constexpr uint32_t E_STOP_SAVED_FLAGS = E_STOP_SAVED_BUTTON | E_STOP_SAVED_SOFTWARE;

// Keeps the E-stops over a watchdog restart; a power-on ends them. This memory
// is not initialized, so it is random at power-on.
RTC_NOINIT_ATTR uint32_t savedEStop;

}  // namespace

SerialHandler serialHandler(Serial);
ondos::SafetyManager safety;
ondos::PlatformController platform;
ondos::MotorController motors;
ondos::IMUHandler imu;
ondos::GloveHandler glove;
#ifdef ONDOS_ENABLE_LED_PANEL
ondos::LedPanel ledPanel;
#endif
ondos::serial::PlatformState platformState{};
ondos::serial::Warning warning{};
bool hasWarning = false;
uint32_t lastPlatformStateMs = 0;
uint32_t lastGloveStatusFwdMs = 0;
uint32_t lastImuReadMs = 0;
bool hasGloveData = false;
uint32_t lastGloveDataMs = 0;
bool hasEspNowGloveSeq = false;
uint16_t lastEspNowGloveSeq = 0;
bool hasSentGloveStatus = false;
ondos::espnow::GloveStatus lastGloveStatus{};
bool isVibrationEnabled = true;
uint8_t vibrationIntensityPct = DEFAULT_VIBRATION_INTENSITY_PCT;
uint8_t lastPlatformCalibrateRequest = 0;
uint8_t gloveCalibrateCounter = 0;
bool hasLastMode = false;
ondos::Mode lastMode = ondos::Mode::Glove;

bool isEStopPressed = false;   // debounced
bool isEStopReleased = false;  // debounced; false as soon as one reading is pressed
bool lastEStopReading = false;
uint32_t eStopReadingSinceMs = 0;

bool isServoPowerOn = false;
bool isImuCalibrated = false;
uint32_t levelHeldSinceMs = 0;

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

ondos::SafetyManager::EStopLatches loadEStopLatches() {
  ondos::SafetyManager::EStopLatches latches;
  const bool isSaved = (savedEStop & ~E_STOP_SAVED_FLAGS) == E_STOP_SAVED;
  if (esp_reset_reason() == ESP_RST_POWERON || !isSaved) {
    return latches;
  }
  latches.is_button = (savedEStop & E_STOP_SAVED_BUTTON) != 0;
  latches.is_software = (savedEStop & E_STOP_SAVED_SOFTWARE) != 0;
  return latches;
}

void saveEStopLatches() {
  const ondos::SafetyManager::EStopLatches latches = safety.getEStopLatches();
  savedEStop = E_STOP_SAVED | (latches.is_button ? E_STOP_SAVED_BUTTON : 0) |
               (latches.is_software ? E_STOP_SAVED_SOFTWARE : 0);
}

void startHardwareWatchdog() {
  esp_task_wdt_config_t config = {};
  config.timeout_ms = HW_WATCHDOG_TIMEOUT_MS;
  config.idle_core_mask = WATCHED_IDLE_CORES;
  config.trigger_panic = true;
  // The Arduino core may have started the task watchdog already.
  if (esp_task_wdt_init(&config) == ESP_ERR_INVALID_STATE) {
    esp_task_wdt_reconfigure(&config);
  }
  esp_task_wdt_add(nullptr);  // watch the loop task
}

bool readEStopPin() { return digitalRead(E_STOP_PIN) == LOW; }

void setServoPower(bool isOn) {
  isServoPowerOn = isOn;
  digitalWrite(SERVO_POWER_PIN, isOn ? HIGH : LOW);
}

void updateEStopButton(uint32_t nowMs) {
  const bool reading = readEStopPin();
  if (reading != lastEStopReading) {
    lastEStopReading = reading;
    eStopReadingSinceMs = nowMs;
  }
  const bool isStable = nowMs - eStopReadingSinceMs >= E_STOP_DEBOUNCE_MS;
  if (isStable) {
    isEStopPressed = reading;
  }
  isEStopReleased = isStable && !reading;
  if (!isEStopReleased) {
    setServoPower(false);  // does not wait for the debounce
  }
  safety.setEStopButton(isEStopPressed);
}

void updateModeButton(uint32_t nowMs) {
  const uint32_t pressesBefore = platform.getModeButtonPresses();
  platform.updateMode(nowMs);
  if (platform.getModeButtonPresses() != pressesBefore) {
    safety.onShortPress(nowMs);
  }
}

void updateImu(uint32_t nowMs) {
  if (nowMs - lastImuReadMs < IMU_READ_PERIOD_MS) {
    return;
  }
  lastImuReadMs = nowMs;

  const bool isRead = imu.readIMU();
  const ondos::PlateTilt tilt = imu.getTilt();
  safety.setImuFault(imu.hasFault());
  safety.setPlateTilt(tilt.tilt_x_deg, tilt.tilt_y_deg, isRead);
}

// Runs once after each start. Until it succeeds, fault = calibration holds the
// plate level. Without servo power the plate may hang at an angle. GPIO 11 does
// not show that the battery or the regulator is on.
void calibrateImuWhenLevel(uint32_t nowMs) {
  if (isImuCalibrated) {
    return;
  }
  if (!isServoPowerOn || imu.hasFault()) {
    levelHeldSinceMs = nowMs;
    return;
  }
  if (nowMs - levelHeldSinceMs < LEVEL_SETTLE_MS) {
    return;
  }
  levelHeldSinceMs = nowMs;  // wait again before the next try
  isImuCalibrated = imu.calibrate(IMU_CALIBRATION_SAMPLES);
  safety.setImuCalibrated(isImuCalibrated);
}

void handleTargetTilt(const uint8_t* payload, uint32_t nowMs) {
  ondos::serial::TargetTilt target;
  memcpy(&target, payload, sizeof(target));
  if (safety.onTargetTilt(target.target_tilt_x_deg, target.target_tilt_y_deg, nowMs)) {
    platform.setTargetTilt(target.target_tilt_x_deg, target.target_tilt_y_deg);
  }
}

bool isGloveConnected(uint32_t nowMs) {
  return (hasGloveData && (nowMs - lastGloveDataMs < ondos::GLOVE_DATA_LOSS_MS)) ||
         glove.isGloveConnected(nowMs);
}

void forwardGloveSample(const ondos::serial::GloveDataFwd& fwd, uint32_t nowMs) {
  platform.onGloveData(fwd.hand_tilt_x_deg, fwd.hand_tilt_y_deg);
  hasGloveData = true;
  lastGloveDataMs = nowMs;
  serialHandler.sendFrame(reinterpret_cast<const uint8_t*>(&fwd), sizeof(fwd));
}

void forwardGloveStatus(uint32_t nowMs) {
  if (!glove.hasGloveStatus() || !isGloveConnected(nowMs)) {
    return;
  }
  const ondos::espnow::GloveStatus status = glove.getGloveStatus();
  const bool isChanged = !hasSentGloveStatus ||
                         status.battery_pct != lastGloveStatus.battery_pct ||
                         status.firmware_version != lastGloveStatus.firmware_version;
  const bool isDue = (nowMs - lastGloveStatusFwdMs) >= GLOVE_STATUS_PERIOD_MS;
  if (!isChanged && !isDue) {
    return;
  }

  hasSentGloveStatus = true;
  lastGloveStatus = status;
  lastGloveStatusFwdMs = nowMs;
  ondos::serial::GloveStatusFwd fwd{};
  fwd.battery_pct = status.battery_pct;
  fwd.firmware_version = status.firmware_version;
  serialHandler.sendFrame(reinterpret_cast<const uint8_t*>(&fwd), sizeof(fwd));
}

void updateGloveInbound(uint32_t nowMs) {
  if (glove.hasGloveData()) {
    const ondos::espnow::GloveData data = glove.getGloveData();
    if (!hasEspNowGloveSeq || data.seq != lastEspNowGloveSeq) {
      hasEspNowGloveSeq = true;
      lastEspNowGloveSeq = data.seq;

      ondos::serial::GloveDataFwd fwd{};
      fwd.seq = data.seq;
      fwd.hand_tilt_x_deg = data.hand_tilt_x_deg;
      fwd.hand_tilt_y_deg = data.hand_tilt_y_deg;
      fwd.ax_m_s2 = data.ax_m_s2;
      fwd.ay_m_s2 = data.ay_m_s2;
      fwd.az_m_s2 = data.az_m_s2;
      fwd.gx_deg_s = data.gx_deg_s;
      fwd.gy_deg_s = data.gy_deg_s;
      fwd.gz_deg_s = data.gz_deg_s;
      fwd.is_calibrated = data.is_calibrated;
      fwd.rssi_dbm = glove.getRssiDbm();
      forwardGloveSample(fwd, nowMs);
    }
  }
  forwardGloveStatus(nowMs);
  safety.setGloveConnected(isGloveConnected(nowMs));
}

// Mirror PlatformController's calibration count as a persistent non-zero
// counter (IF-01) so lost GameInfo packets are recovered at the next 5 Hz tick.
uint8_t currentCalibrateRequest() {
  const uint8_t current = platform.getCalibrateRequest();
  if (current != lastPlatformCalibrateRequest) {
    lastPlatformCalibrateRequest = current;
    if (++gloveCalibrateCounter == 0) {
      gloveCalibrateCounter = 1;
    }
  }
  return gloveCalibrateCounter;
}

void sendGloveHaptics(const ondos::SafetyManager::Output& decision) {
  if (hasWarning) {
    hasWarning = false;
    if (decision.mode == ondos::Mode::Glove && decision.state == ondos::State::Playing) {
      glove.sendWarningHaptic(static_cast<ondos::WarningKind>(warning.kind),
                              warning.intensity_pct);
    }
  }
  if (hasLastMode && decision.mode != lastMode) {
    glove.sendHaptic(ondos::HapticPattern::ModeChanged,
                     FULL_HAPTIC_INTENSITY_PCT, FULL_PATTERN_DURATION_MS);
  }
  hasLastMode = true;
  lastMode = decision.mode;

  // ASSUMPTION (IF-01 pattern table): pattern 4 (Calibrated) is played locally by
  // the glove after every calibration; not sent here to avoid double-pulsing.
}

void updateGloveOutbound(const ondos::SafetyManager::Output& decision, uint32_t nowMs) {
  glove.setGameInfo(decision.mode, decision.state, isVibrationEnabled,
                    vibrationIntensityPct, currentCalibrateRequest());
  glove.update(nowMs);
  sendGloveHaptics(decision);
}

#ifdef ONDOS_ENABLE_SERIAL_TEST_MESSAGES
void handleInjectGloveData(const uint8_t* payload, uint32_t nowMs) {
  ondos::serial::InjectGloveData injected;
  memcpy(&injected, payload, sizeof(injected));
  ondos::serial::GloveDataFwd fwd{};
  fwd.seq = injected.seq;
  fwd.hand_tilt_x_deg = injected.hand_tilt_x_deg;
  fwd.hand_tilt_y_deg = injected.hand_tilt_y_deg;
  fwd.ax_m_s2 = injected.ax_m_s2;
  fwd.ay_m_s2 = injected.ay_m_s2;
  fwd.az_m_s2 = injected.az_m_s2;
  fwd.gx_deg_s = injected.gx_deg_s;
  fwd.gy_deg_s = injected.gy_deg_s;
  fwd.gz_deg_s = injected.gz_deg_s;
  fwd.is_calibrated = injected.is_calibrated;
  fwd.rssi_dbm = INJECTED_GLOVE_RSSI_DBM;
  forwardGloveSample(fwd, nowMs);
}
#endif

void handleCommand(const uint8_t* payload) {
  ondos::serial::Command command;
  memcpy(&command, payload, sizeof(command));
  if (command.cmd == static_cast<uint8_t>(ondos::SerialCommand::CalibrateGlove)) {
    platform.requestGloveCalibration();
    return;
  }
  safety.onCommand(command.cmd);
}

void handleIncomingPacket(const uint8_t* payload, uint32_t nowMs) {
  switch (payload[0]) {
    case ondos::serial::MSG_HOST_STATE: {
      ondos::serial::HostState hostState;
      memcpy(&hostState, payload, sizeof(hostState));
      safety.onHostState(hostState.state, hostState.mode, nowMs);
      break;
    }
    case ondos::serial::MSG_TARGET_TILT:
      handleTargetTilt(payload, nowMs);
      break;
    case ondos::serial::MSG_WARNING:
      memcpy(&warning, payload, sizeof(warning));
      hasWarning = true;
      break;
    case ondos::serial::MSG_SETTINGS: {
      ondos::serial::Settings settings;
      memcpy(&settings, payload, sizeof(settings));
      platform.onSettings(settings);
      isVibrationEnabled = (settings.is_vibration_enabled != 0);
      vibrationIntensityPct = settings.vibration_intensity_pct;
      break;
    }
    case ondos::serial::MSG_COMMAND:
      handleCommand(payload);
      break;
#ifdef ONDOS_ENABLE_SERIAL_TEST_MESSAGES
    case ondos::serial::MSG_INJECT_GLOVE_DATA:
      handleInjectGloveData(payload, nowMs);
      break;
#endif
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

void sendPlatformState(const ondos::SafetyManager::Output& decision, uint32_t nowMs) {
  if (nowMs - lastPlatformStateMs < PLATFORM_STATE_PERIOD_MS) {
    return;
  }
  lastPlatformStateMs += PLATFORM_STATE_PERIOD_MS;
  if (nowMs - lastPlatformStateMs >= PLATFORM_STATE_PERIOD_MS) {
    lastPlatformStateMs = nowMs;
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
  platformState.is_glove_connected = isGloveConnected(nowMs) ? 1 : 0;
  platformState.fault = static_cast<uint8_t>(decision.fault);
  serialHandler.sendFrame(reinterpret_cast<const uint8_t*>(&platformState),
                          sizeof(platformState));
}

// The servos get power only together with a valid signal.
void updateMotors(const ondos::SafetyManager::Output& decision) {
  const bool isOutputSet =
      motors.setMotorOutput(platform.getAppliedTiltX(), platform.getAppliedTiltY());
  safety.setMotorFault(!isOutputSet);
  setServoPower(decision.is_servo_power_allowed && isEStopReleased && isOutputSet);
}

ondos::ServoCalibration makeServoCalibration(float usPerDeg, uint32_t pulseRangeUs) {
  ondos::ServoCalibration calibration;
  calibration.us_per_deg = usPerDeg;
  calibration.min_pulse_us = calibration.neutral_pulse_us - pulseRangeUs;
  calibration.max_pulse_us = calibration.neutral_pulse_us + pulseRangeUs;
  return calibration;
}

void setup() {
  pinMode(SERVO_POWER_PIN, OUTPUT);
  setServoPower(false);

  Serial.begin(SERIAL_BAUD);
#if ARDUINO_USB_CDC_ON_BOOT
  // A USB write waits when the laptop stops reading, long enough to trip the
  // watchdog. Never wait: the bridge rejects a cut-off frame by its CRC.
  Serial.setTxTimeoutMs(0);
#endif  // the UART port has no such wait

  pinMode(E_STOP_PIN, INPUT_PULLUP);
#ifdef ONDOS_ENABLE_LED_PANEL
  platform.begin(ondos::PlatformController::MODE_BUTTON_PIN, -1);  // the five LEDs replace the one mode LED
  ledPanel.begin(millis());
#else
  platform.begin();
#endif
  // A failed begin() is reported by the first loop as fault = motor / imu.
  motors.begin();
  ondos::ServoCalibration servoXCalibration = makeServoCalibration(SERVO_X_US_PER_PLATE_DEG, SERVO_X_PULSE_RANGE_US);
  ondos::ServoCalibration servoYCalibration = makeServoCalibration(SERVO_Y_US_PER_PLATE_DEG, SERVO_Y_PULSE_RANGE_US);
  // Board frame (D4): +x is the player's right edge, +y the far edge. On this platform both
  // servos are mounted the other way round, so both are inverted.
  servoXCalibration.is_inverted = true;
  servoYCalibration.is_inverted = true;
  motors.setCalibration(servoXCalibration, servoYCalibration);
  imu.begin();
  if (!glove.begin()) {
    ESP_LOGE("ondos", "GloveHandler::begin() failed; ESP-NOW glove disabled");
  }

  const uint32_t nowMs = millis();
  lastPlatformStateMs = nowMs;
  lastGloveStatusFwdMs = nowMs;
  eStopReadingSinceMs = nowMs;
  levelHeldSinceMs = nowMs;
  isEStopPressed = lastEStopReading = readEStopPin();  // may be pressed at power-on
  safety.begin(nowMs, wasResetByWatchdog(), loadEStopLatches());
  startHardwareWatchdog();
}

void loop() {
  esp_task_wdt_reset();
  safety.checkWatchdog(millis());

  readSerialFrames();
  const uint32_t nowMs = millis();
  updateEStopButton(nowMs);
  saveEStopLatches();
  updateModeButton(nowMs);
  updateImu(nowMs);
  calibrateImuWhenLevel(nowMs);
  updateGloveInbound(nowMs);

  const ondos::SafetyManager::Output decision = safety.update(nowMs);
  platform.update(decision, nowMs);
#ifdef ONDOS_ENABLE_LED_PANEL
  ledPanel.update(decision.mode, decision.is_e_stop, nowMs);
#endif
  updateGloveOutbound(decision, nowMs);
  updateMotors(decision);

  sendPlatformState(decision, nowMs);
}
