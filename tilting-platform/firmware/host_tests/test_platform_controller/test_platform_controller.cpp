// Host tests of PlatformController together with SafetyManager and
// MotorController, called in the same order as loop() in main.cpp.
//   pio test -e native
#include <Arduino.h>
#include <unity.h>

#include <cmath>

#include "../../src/MotorController.h"
#include "../../src/PlatformController.h"
#include "../../src/SafetyManager.h"

using ondos::Fault;
using ondos::Mode;
using ondos::MotorController;
using ondos::PlatformController;
using ondos::PlatformSource;
using ondos::SafetyManager;
using ondos::SerialCommand;
using ondos::State;
using Output = SafetyManager::Output;

namespace {

constexpr uint32_t START_MS = 1000;
constexpr uint32_t LOOP_MS = 10;
constexpr uint32_t HOST_STATE_PERIOD_MS = 100;
constexpr uint32_t SHORT_PRESS_MS = 100;
constexpr uint32_t LONG_PRESS_MS = 3100;
constexpr uint32_t NEUTRAL_PULSE_US = 1500;
constexpr float TOLERANCE_DEG = 0.01f;
constexpr float TARGET_DEG = 8.0f;
constexpr float MAX_STEP_DEG = 60.0f * 0.010f;  // default speed limit in one loop

SafetyManager safety;
PlatformController platform;
MotorController motors;
uint32_t now_ms = 0;
int& mode_button_level = stub_pin_levels[PlatformController::MODE_BUTTON_PIN];
const int& mode_led_level = stub_pin_levels[PlatformController::MODE_LED_PIN];

uint8_t code(SerialCommand command) { return static_cast<uint8_t>(command); }

void ignorePwm(int, uint32_t, void*) {}

Output step() {
  now_ms += LOOP_MS;
  safety.checkWatchdog(now_ms);

  const uint32_t presses_before = platform.getModeButtonPresses();
  platform.updateMode(now_ms);
  if (platform.getModeButtonPresses() != presses_before) {
    safety.onShortPress(now_ms);
  }

  const Output output = safety.update(now_ms);
  platform.update(output, now_ms);
  safety.setMotorFault(
      !motors.setMotorOutput(platform.getAppliedTiltX(), platform.getAppliedTiltY()));
  return output;
}

void sendTarget(float x_deg, float y_deg) {
  if (safety.onTargetTilt(x_deg, y_deg, now_ms)) {
    platform.setTargetTilt(x_deg, y_deg);
  }
}

Output online(uint32_t duration_ms, State state, Mode mode, bool sends_targets = false) {
  Output output;
  for (uint32_t elapsed_ms = 0; elapsed_ms < duration_ms; elapsed_ms += LOOP_MS) {
    if (elapsed_ms % HOST_STATE_PERIOD_MS == 0) {
      safety.onHostState(static_cast<uint8_t>(state), static_cast<uint8_t>(mode), now_ms);
    }
    if (sends_targets) {
      sendTarget(TARGET_DEG, -TARGET_DEG);
    }
    output = step();
  }
  return output;
}

Output offline(uint32_t duration_ms) {
  Output output;
  for (uint32_t elapsed_ms = 0; elapsed_ms < duration_ms; elapsed_ms += LOOP_MS) {
    output = step();
  }
  return output;
}

void pressModeButtonOffline(uint32_t duration_ms) {
  mode_button_level = LOW;
  offline(duration_ms);
  mode_button_level = HIGH;
  offline(SHORT_PRESS_MS);
}

void assertTilt(float x_deg, float y_deg) {
  TEST_ASSERT_FLOAT_WITHIN(TOLERANCE_DEG, x_deg, platform.getAppliedTiltX());
  TEST_ASSERT_FLOAT_WITHIN(TOLERANCE_DEG, y_deg, platform.getAppliedTiltY());
  TEST_ASSERT_FLOAT_WITHIN(TOLERANCE_DEG, x_deg, motors.getTiltXDeg());
  TEST_ASSERT_FLOAT_WITHIN(TOLERANCE_DEG, y_deg, motors.getTiltYDeg());
}

ondos::serial::Settings makeSettings(float max_tilt_deg, float max_tilt_speed_deg_s) {
  ondos::serial::Settings settings{};
  settings.max_tilt_deg = max_tilt_deg;
  settings.max_tilt_speed_deg_s = max_tilt_speed_deg_s;
  settings.glove_gain = 1.0f;
  return settings;
}

}  // namespace

void setUp() {
  now_ms = START_MS;
  mode_button_level = HIGH;
  platform = PlatformController{};
  platform.begin();
  motors = MotorController{};
  motors.begin(MotorController::DEFAULT_SERVO_X_PIN, MotorController::DEFAULT_SERVO_Y_PIN,
               ignorePwm);
  safety.begin(now_ms, false, {});
  safety.setImuCalibrated(true);
  safety.setPlateTilt(0.0f, 0.0f, true);
  safety.setGloveConnected(true);
}

void tearDown() {}

// --- Tilt output ---

void test_ai_target_is_reached_within_speed_limit() {
  online(20, State::Playing, Mode::Ai, true);
  const float before_deg = platform.getAppliedTiltX();
  online(10, State::Playing, Mode::Ai, true);
  TEST_ASSERT_FLOAT_WITHIN(TOLERANCE_DEG, MAX_STEP_DEG, platform.getAppliedTiltX() - before_deg);

  online(500, State::Playing, Mode::Ai, true);
  assertTilt(TARGET_DEG, -TARGET_DEG);
}

void test_calls_in_the_same_ms_do_not_move_the_plate() {
  const Output output = online(20, State::Playing, Mode::Ai, true);
  const float before_deg = platform.getAppliedTiltX();
  platform.update(output, now_ms);
  platform.update(output, now_ms);
  TEST_ASSERT_EQUAL_FLOAT(before_deg, platform.getAppliedTiltX());
}

void test_non_finite_target_keeps_the_last_one() {
  online(500, State::Playing, Mode::Ai, true);
  sendTarget(NAN, 0.0f);
  step();
  assertTilt(TARGET_DEG, -TARGET_DEG);
}

void test_settings_are_limited_to_hardware_bounds() {
  platform.onSettings(makeSettings(90.0f, 1000.0f));
  TEST_ASSERT_EQUAL_FLOAT(PlatformController::HW_MAX_TILT_DEG,
                          platform.getSettings().max_tilt_deg);
  TEST_ASSERT_EQUAL_FLOAT(PlatformController::HW_MAX_TILT_SPEED_DEG_S,
                          platform.getSettings().max_tilt_speed_deg_s);
}

void test_slowest_speed_levels_within_1_s() {
  platform.onSettings(makeSettings(90.0f, 1.0f));
  TEST_ASSERT_EQUAL_FLOAT(PlatformController::MIN_TILT_SPEED_DEG_S,
                          platform.getSettings().max_tilt_speed_deg_s);

  for (int i = 0; i < 100; ++i) {
    sendTarget(90.0f, -90.0f);
    online(LOOP_MS, State::Playing, Mode::Ai);
  }
  assertTilt(PlatformController::HW_MAX_TILT_DEG, -PlatformController::HW_MAX_TILT_DEG);

  online(ondos::COMMAND_TIMEOUT_MS + 1000, State::Playing, Mode::Ai);
  TEST_ASSERT_TRUE(std::fabs(platform.getAppliedTiltX()) < SafetyManager::LEVEL_TILT_DEG);
  TEST_ASSERT_TRUE(std::fabs(platform.getAppliedTiltY()) < SafetyManager::LEVEL_TILT_DEG);
}

void test_target_is_limited_to_max_tilt() {
  platform.onSettings(makeSettings(5.0f, 60.0f));
  online(500, State::Playing, Mode::Ai, true);
  assertTilt(5.0f, -5.0f);
}

void test_glove_uses_deadzone() {
  platform.onGloveData(1.0f, 6.5f);  // default deadzone: 1.5 degrees
  online(2000, State::Playing, Mode::Glove);  // long enough for the glove smoothing to settle
  assertTilt(0.0f, 5.0f);
}

void test_glove_is_smoothed() {
  platform.onGloveData(0.0f, 6.5f);
  online(100, State::Playing, Mode::Glove);
  TEST_ASSERT_TRUE(platform.getAppliedTiltY() > 0.0f);
  TEST_ASSERT_TRUE(platform.getAppliedTiltY() < 4.0f);  // not the full 5 degrees at once
}

// --- SafetyManager decides, PlatformController moves ---

void test_command_timeout_levels_within_1_s() {
  platform.onSettings(makeSettings(12.0f, 60.0f));
  online(500, State::Playing, Mode::Ai, true);
  online(ondos::COMMAND_TIMEOUT_MS + 1000, State::Playing, Mode::Ai);
  assertTilt(0.0f, 0.0f);
}

void test_old_ai_target_is_not_applied_in_simple_mode() {
  online(500, State::Playing, Mode::Ai, true);
  const Output output = online(10, State::Playing, Mode::Simple);
  TEST_ASSERT_EQUAL(static_cast<int>(PlatformSource::None), static_cast<int>(output.source));
  TEST_ASSERT_TRUE(platform.getAppliedTiltX() < TARGET_DEG);
}

void test_e_stop_levels_at_once_and_keeps_pwm_on() {
  online(500, State::Playing, Mode::Ai, true);
  safety.onCommand(code(SerialCommand::EStop));
  online(10, State::Playing, Mode::Ai, true);
  assertTilt(0.0f, 0.0f);
  TEST_ASSERT_EQUAL_UINT32(NEUTRAL_PULSE_US, motors.getPulseXUs());
  TEST_ASSERT_FALSE(motors.isStopped());
  TEST_ASSERT_EQUAL(LOW, mode_led_level);
}

void test_after_clear_plate_levels_first_and_then_ramps() {
  online(500, State::Playing, Mode::Ai, true);
  safety.onCommand(code(SerialCommand::EStop));
  online(100, State::Playing, Mode::Ai, true);
  safety.setPlateTilt(TARGET_DEG, 0.0f, true);
  safety.onCommand(code(SerialCommand::ClearEStop));
  online(500, State::Playing, Mode::Ai, true);
  assertTilt(0.0f, 0.0f);

  safety.setPlateTilt(0.0f, 0.0f, true);
  online(10, State::Playing, Mode::Ai, true);
  TEST_ASSERT_FLOAT_WITHIN(TOLERANCE_DEG, MAX_STEP_DEG, platform.getAppliedTiltX());
}

void test_imu_fault_levels_at_once() {
  online(500, State::Playing, Mode::Ai, true);
  safety.setImuFault(true);
  online(10, State::Playing, Mode::Ai, true);
  assertTilt(0.0f, 0.0f);
}

void test_refused_motor_output_is_a_fault_until_enabled() {
  online(500, State::Playing, Mode::Ai, true);
  motors.stopMotors();
  const Output stopped = online(20, State::Playing, Mode::Ai, true);
  TEST_ASSERT_EQUAL(static_cast<int>(Fault::Motor), static_cast<int>(stopped.fault));
  assertTilt(0.0f, 0.0f);

  motors.enableMotors();
  const Output enabled = online(20, State::Playing, Mode::Ai, true);
  TEST_ASSERT_EQUAL(static_cast<int>(Fault::None), static_cast<int>(enabled.fault));
}

// --- Mode button and LED ---

void test_short_press_starts_glove_without_laptop() {
  platform.onGloveData(6.5f, 0.0f);
  offline(500);
  assertTilt(0.0f, 0.0f);

  pressModeButtonOffline(SHORT_PRESS_MS);
  offline(500);
  TEST_ASSERT_EQUAL_UINT32(1, platform.getModeButtonPresses());
  assertTilt(5.0f, 0.0f);
  TEST_ASSERT_EQUAL(HIGH, mode_led_level);
}

void test_long_press_calibrates_and_is_not_a_short_press() {
  pressModeButtonOffline(LONG_PRESS_MS);
  TEST_ASSERT_EQUAL_UINT32(0, platform.getModeButtonPresses());
  TEST_ASSERT_EQUAL_UINT8(1, platform.getCalibrateRequest());
}

void test_calibration_is_ignored_in_playing() {
  online(100, State::Playing, Mode::Glove);
  platform.requestGloveCalibration();
  TEST_ASSERT_EQUAL_UINT8(0, platform.getCalibrateRequest());

  online(100, State::Ready, Mode::Glove);
  platform.requestGloveCalibration();
  TEST_ASSERT_EQUAL_UINT8(1, platform.getCalibrateRequest());
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_ai_target_is_reached_within_speed_limit);
  RUN_TEST(test_calls_in_the_same_ms_do_not_move_the_plate);
  RUN_TEST(test_non_finite_target_keeps_the_last_one);
  RUN_TEST(test_settings_are_limited_to_hardware_bounds);
  RUN_TEST(test_slowest_speed_levels_within_1_s);
  RUN_TEST(test_target_is_limited_to_max_tilt);
  RUN_TEST(test_glove_uses_deadzone);
  RUN_TEST(test_glove_is_smoothed);
  RUN_TEST(test_command_timeout_levels_within_1_s);
  RUN_TEST(test_old_ai_target_is_not_applied_in_simple_mode);
  RUN_TEST(test_e_stop_levels_at_once_and_keeps_pwm_on);
  RUN_TEST(test_after_clear_plate_levels_first_and_then_ramps);
  RUN_TEST(test_imu_fault_levels_at_once);
  RUN_TEST(test_refused_motor_output_is_a_fault_until_enabled);
  RUN_TEST(test_short_press_starts_glove_without_laptop);
  RUN_TEST(test_long_press_calibrates_and_is_not_a_short_press);
  RUN_TEST(test_calibration_is_ignored_in_playing);
  return UNITY_END();
}
