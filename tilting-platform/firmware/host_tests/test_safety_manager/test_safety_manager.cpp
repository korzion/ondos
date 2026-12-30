// Host tests of SafetyManager (A-R5, A.8, IF-02 "ESP32 behaviour").
//   pio test -e native
#include <unity.h>

#include <cmath>

#include "../../src/SafetyManager.h"

using ondos::Fault;
using ondos::Mode;
using ondos::PlatformSource;
using ondos::SafetyManager;
using ondos::SerialCommand;
using ondos::State;
using Output = SafetyManager::Output;
using Reason = SafetyManager::SafeReason;

namespace {

constexpr uint32_t START_MS = 1000;
constexpr uint32_t LOOP_MS = 10;
constexpr uint32_t HOST_STATE_PERIOD_MS = 100;
constexpr float TILTED_DEG = 5.0f;

SafetyManager safety;
uint32_t now_ms = 0;

template <typename Enum>
constexpr uint8_t code(Enum value) {
  return static_cast<uint8_t>(value);
}

void start(uint32_t start_ms, bool was_reset_by_watchdog = false,
           SafetyManager::EStopLatches saved_latches = {}) {
  now_ms = start_ms;
  safety.begin(now_ms, was_reset_by_watchdog, saved_latches);
  safety.setImuCalibrated(true);
  safety.setPlateTilt(0.0f, 0.0f, true);
  safety.setGloveConnected(true);
}

Output step() {
  now_ms += LOOP_MS;
  safety.checkWatchdog(now_ms);
  return safety.update(now_ms);
}

// Loops with the laptop sending HostState at 10 Hz and, optionally, TargetTilt.
Output online(uint32_t duration_ms, State state, Mode mode, bool sends_targets = false) {
  Output output;
  for (uint32_t elapsed_ms = 0; elapsed_ms < duration_ms; elapsed_ms += LOOP_MS) {
    if (elapsed_ms % HOST_STATE_PERIOD_MS == 0) {
      safety.onHostState(code(state), code(mode), now_ms);
    }
    if (sends_targets) {
      safety.onTargetTilt(2.0f, -3.0f, now_ms);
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

void assertLevel(Reason reason, const Output& output) {
  TEST_ASSERT_EQUAL(code(PlatformSource::None), code(output.source));
  TEST_ASSERT_EQUAL(code(reason), code(output.reason));
}

void assertFollows(PlatformSource source, const Output& output) {
  TEST_ASSERT_EQUAL(code(source), code(output.source));
  TEST_ASSERT_EQUAL(code(Reason::None), code(output.reason));
}

}  // namespace

void setUp() { start(START_MS); }

void tearDown() {}

// --- Laptop link ---

void test_power_on_levels_until_short_press() {
  const Output waiting = offline(500);
  assertLevel(Reason::WaitingForPress, waiting);
  TEST_ASSERT_EQUAL(code(State::NoLaptop), code(waiting.state));

  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
}

void test_laptop_connected_follows_host_state() {
  assertLevel(Reason::NotPlaying, online(200, State::Ready, Mode::Ai, true));
  assertFollows(PlatformSource::Ai, online(200, State::Playing, Mode::Ai, true));
  assertFollows(PlatformSource::Simple, online(200, State::Playing, Mode::Simple, true));
  assertFollows(PlatformSource::Glove, online(200, State::Playing, Mode::Glove));
}

void test_host_state_timeout_is_300_ms() {
  safety.onHostState(code(State::Ready), code(Mode::Glove), START_MS);
  TEST_ASSERT_TRUE(safety.update(START_MS + 299).is_laptop_connected);
  TEST_ASSERT_FALSE(safety.update(START_MS + 300).is_laptop_connected);
}

void test_invalid_host_state_is_not_a_heartbeat() {
  TEST_ASSERT_FALSE(safety.onHostState(code(State::NoLaptop), code(Mode::Glove), now_ms));
  TEST_ASSERT_FALSE(safety.onHostState(code(State::Ready), 9, now_ms));
  TEST_ASSERT_FALSE(safety.update(now_ms).is_laptop_connected);
}

void test_laptop_lost_in_glove_game_keeps_following() {
  online(200, State::Playing, Mode::Glove);
  const Output output = offline(1000);
  TEST_ASSERT_FALSE(output.is_laptop_connected);
  assertFollows(PlatformSource::Glove, output);
}

void test_laptop_lost_in_ai_levels_until_press() {
  online(200, State::Playing, Mode::Ai, true);
  const Output lost = offline(1000);
  assertLevel(Reason::LaptopLost, lost);
  TEST_ASSERT_EQUAL(code(Mode::Ai), code(lost.mode));

  safety.onShortPress(now_ms);
  const Output pressed = offline(20);
  assertFollows(PlatformSource::Glove, pressed);
  TEST_ASSERT_EQUAL(code(Mode::Glove), code(pressed.mode));
}

void test_laptop_lost_while_paused_levels() {
  online(200, State::Paused, Mode::Glove);
  assertLevel(Reason::LaptopLost, offline(1000));
}

void test_laptop_back_wins() {
  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(100));
  assertLevel(Reason::NotPlaying, online(200, State::Ready, Mode::Ai));
}

void test_press_with_laptop_does_not_count_after_it_is_lost() {
  online(200, State::Ready, Mode::Glove);
  safety.onShortPress(now_ms);
  assertLevel(Reason::LaptopLost, offline(1000));
}

void test_press_in_the_loop_of_the_link_loss_counts() {
  safety.onHostState(code(State::Ready), code(Mode::Glove), START_MS);
  safety.update(START_MS);
  now_ms = START_MS + ondos::HOST_STATE_TIMEOUT_MS;
  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, safety.update(now_ms));
}

void test_glove_lost_levels() {
  assertFollows(PlatformSource::Glove, online(200, State::Playing, Mode::Glove));
  safety.setGloveConnected(false);
  assertLevel(Reason::GloveLost, online(20, State::Playing, Mode::Glove));
}

// --- Command timeout ---

void test_command_timeout_is_200_ms() {
  safety.onHostState(code(State::Playing), code(Mode::Ai), START_MS);
  safety.onTargetTilt(2.0f, -3.0f, START_MS);
  assertFollows(PlatformSource::Ai, safety.update(START_MS + 199));
  assertLevel(Reason::CommandTimeout, safety.update(START_MS + 200));
}

void test_non_finite_target_does_not_restart_timeout() {
  safety.onHostState(code(State::Playing), code(Mode::Ai), START_MS);
  safety.onTargetTilt(2.0f, -3.0f, START_MS);
  TEST_ASSERT_FALSE(safety.onTargetTilt(NAN, 1.0f, START_MS + 150));
  TEST_ASSERT_FALSE(safety.onTargetTilt(1.0f, INFINITY, START_MS + 150));
  assertLevel(Reason::CommandTimeout, safety.update(START_MS + 200));
}

void test_target_from_before_pause_is_not_followed() {
  online(200, State::Playing, Mode::Ai, true);
  online(50, State::Paused, Mode::Ai);
  assertLevel(Reason::CommandTimeout, online(10, State::Playing, Mode::Ai));
}

void test_ai_target_is_not_followed_in_simple_mode() {
  assertFollows(PlatformSource::Ai, online(200, State::Playing, Mode::Ai, true));
  assertLevel(Reason::CommandTimeout, online(10, State::Playing, Mode::Simple));
  assertFollows(PlatformSource::Simple, online(10, State::Playing, Mode::Simple, true));
}

// --- E-stop ---

void test_software_e_stop_locks_until_clear() {
  online(200, State::Playing, Mode::Ai, true);
  TEST_ASSERT_TRUE(safety.onCommand(code(SerialCommand::EStop)));
  const Output stopped = online(500, State::Playing, Mode::Ai, true);
  assertLevel(Reason::EStop, stopped);
  TEST_ASSERT_TRUE(stopped.is_e_stop);
  TEST_ASSERT_EQUAL(code(State::EStop), code(stopped.state));

  TEST_ASSERT_TRUE(safety.onCommand(code(SerialCommand::ClearEStop)));
  assertFollows(PlatformSource::Ai, online(100, State::Playing, Mode::Ai, true));
}

void test_plate_must_be_level_after_clear() {
  safety.onCommand(code(SerialCommand::EStop));
  online(100, State::Playing, Mode::Ai, true);
  safety.setPlateTilt(TILTED_DEG, 0.0f, true);
  safety.onCommand(code(SerialCommand::ClearEStop));
  assertLevel(Reason::LevelAfterClear, online(500, State::Playing, Mode::Ai, true));

  safety.setPlateTilt(0.0f, 0.0f, true);
  assertFollows(PlatformSource::Ai, online(20, State::Playing, Mode::Ai, true));
  safety.setPlateTilt(TILTED_DEG, 0.0f, true);  // level is needed only once
  assertFollows(PlatformSource::Ai, online(20, State::Playing, Mode::Ai, true));
}

void test_level_means_both_axes_below_2_5_deg_and_valid() {
  safety.onCommand(code(SerialCommand::EStop));
  safety.onCommand(code(SerialCommand::ClearEStop));

  safety.setPlateTilt(2.5f, 0.0f, true);
  assertLevel(Reason::LevelAfterClear, offline(20));
  safety.setPlateTilt(0.0f, -2.5f, true);
  assertLevel(Reason::LevelAfterClear, offline(20));
  safety.setPlateTilt(NAN, 0.0f, true);
  assertLevel(Reason::LevelAfterClear, offline(20));
  safety.setPlateTilt(0.0f, 0.0f, false);
  assertLevel(Reason::LevelAfterClear, offline(20));

  safety.setPlateTilt(2.49f, -2.49f, true);
  assertLevel(Reason::WaitingForPress, offline(20));
}

void test_plate_not_level_after_clear_is_a_motor_fault_until_next_clear() {
  safety.setPlateTilt(TILTED_DEG, 0.0f, true);
  safety.onCommand(code(SerialCommand::EStop));
  const uint32_t long_e_stop_ms = SafetyManager::LEVEL_TIMEOUT_MS + 1000;
  TEST_ASSERT_EQUAL(code(Fault::None),
                    code(online(long_e_stop_ms, State::EStop, Mode::Ai).fault));

  safety.onCommand(code(SerialCommand::ClearEStop));
  const Output waiting =
      online(SafetyManager::LEVEL_TIMEOUT_MS - LOOP_MS, State::Playing, Mode::Ai, true);
  assertLevel(Reason::LevelAfterClear, waiting);
  TEST_ASSERT_EQUAL(code(Fault::None), code(waiting.fault));

  const Output late = online(2 * LOOP_MS, State::Playing, Mode::Ai, true);
  assertLevel(Reason::Fault, late);
  TEST_ASSERT_EQUAL(code(Fault::Motor), code(late.fault));
  TEST_ASSERT_FALSE(late.is_servo_power_allowed);

  // Swinging through level without power, or clear_e_stop without an E-stop.
  safety.setPlateTilt(0.0f, 0.0f, true);
  safety.onCommand(code(SerialCommand::ClearEStop));
  const Output level = online(100, State::Playing, Mode::Ai, true);
  assertLevel(Reason::Fault, level);
  TEST_ASSERT_FALSE(level.is_servo_power_allowed);

  safety.setPlateTilt(TILTED_DEG, 0.0f, true);
  safety.onCommand(code(SerialCommand::EStop));
  TEST_ASSERT_FALSE(online(100, State::EStop, Mode::Ai).is_servo_power_allowed);
  safety.onCommand(code(SerialCommand::ClearEStop));
  const Output retry = online(100, State::Playing, Mode::Ai, true);
  assertLevel(Reason::LevelAfterClear, retry);
  TEST_ASSERT_TRUE(retry.is_servo_power_allowed);

  safety.setPlateTilt(0.0f, 0.0f, true);
  assertFollows(PlatformSource::Ai, online(20, State::Playing, Mode::Ai, true));
}

void test_button_without_laptop_retries_after_level_fault() {
  safety.setPlateTilt(TILTED_DEG, 0.0f, true);
  safety.setEStopButton(true);
  offline(100);
  safety.setEStopButton(false);
  TEST_ASSERT_EQUAL(code(Fault::Motor),
                    code(offline(SafetyManager::LEVEL_TIMEOUT_MS + 100).fault));

  safety.setEStopButton(true);
  offline(100);
  safety.setEStopButton(false);
  const Output retry = offline(100);
  assertLevel(Reason::LevelAfterClear, retry);
  TEST_ASSERT_TRUE(retry.is_servo_power_allowed);
}

void test_imu_fault_after_clear_is_not_reported_as_motor_fault() {
  safety.setPlateTilt(0.0f, 0.0f, false);
  safety.setImuFault(true);
  safety.onCommand(code(SerialCommand::EStop));
  safety.onCommand(code(SerialCommand::ClearEStop));
  const Output output = offline(SafetyManager::LEVEL_TIMEOUT_MS + 1000);
  TEST_ASSERT_EQUAL(code(Fault::Imu), code(output.fault));
}

void test_uncalibrated_angle_does_not_count_as_level() {
  safety.setImuCalibrated(false);
  safety.onCommand(code(SerialCommand::EStop));
  safety.onCommand(code(SerialCommand::ClearEStop));
  offline(100);

  safety.setPlateTilt(TILTED_DEG, 0.0f, true);
  safety.setImuCalibrated(true);
  assertLevel(Reason::LevelAfterClear, offline(100));
}

void test_software_e_stop_survives_restart_until_clear() {
  safety.onCommand(code(SerialCommand::EStop));
  start(START_MS, true, safety.getEStopLatches());
  offline(SafetyManager::WATCHDOG_FAULT_HOLD_MS + 100);
  safety.onShortPress(now_ms);
  assertLevel(Reason::EStop, offline(100));

  TEST_ASSERT_TRUE(safety.onCommand(code(SerialCommand::ClearEStop)));
  TEST_ASSERT_FALSE(safety.getEStopLatches().is_software);
  assertLevel(Reason::WaitingForPress, offline(100));
}

void test_calibrate_glove_is_not_a_safety_command() {
  TEST_ASSERT_FALSE(safety.onCommand(code(SerialCommand::CalibrateGlove)));
  TEST_ASSERT_FALSE(safety.isEStopActive());
}

void test_button_with_laptop_needs_release_and_clear() {
  online(200, State::Playing, Mode::Glove);
  safety.setEStopButton(true);
  assertLevel(Reason::EStop, online(100, State::Playing, Mode::Glove));
  TEST_ASSERT_FALSE(safety.onCommand(code(SerialCommand::ClearEStop)));

  safety.setEStopButton(false);
  TEST_ASSERT_TRUE(online(500, State::EStop, Mode::Glove).is_e_stop);
  TEST_ASSERT_TRUE(safety.onCommand(code(SerialCommand::ClearEStop)));
  TEST_ASSERT_FALSE(online(100, State::Setup, Mode::Glove).is_e_stop);
}

void test_button_without_laptop_clears_on_release_and_needs_press() {
  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(100));
  safety.setEStopButton(true);
  assertLevel(Reason::EStop, offline(100));
  safety.onShortPress(now_ms);  // ignored during the E-stop

  safety.setEStopButton(false);
  const Output released = offline(100);
  TEST_ASSERT_FALSE(released.is_e_stop);
  assertLevel(Reason::WaitingForPress, released);

  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
}

void test_button_released_before_laptop_lost_stays_latched() {
  online(200, State::Playing, Mode::Glove);
  safety.setEStopButton(true);
  online(100, State::Playing, Mode::Glove);
  safety.setEStopButton(false);
  TEST_ASSERT_TRUE(online(100, State::Playing, Mode::Glove).is_e_stop);

  const Output lost = offline(1000);
  assertLevel(Reason::EStop, lost);
  TEST_ASSERT_FALSE(lost.is_servo_power_allowed);

  safety.setEStopButton(true);
  offline(100);
  safety.setEStopButton(false);
  const Output released = offline(100);
  TEST_ASSERT_FALSE(released.is_e_stop);
  TEST_ASSERT_TRUE(released.is_servo_power_allowed);
  assertLevel(Reason::LaptopLost, released);  // no glove before a press, although it was playing

  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
}

void test_software_e_stop_survives_laptop_loss_and_button_release() {
  online(200, State::Playing, Mode::Glove);
  safety.onCommand(code(SerialCommand::EStop));
  assertLevel(Reason::EStop, offline(1000));

  safety.setEStopButton(true);
  offline(100);
  safety.setEStopButton(false);
  offline(100);
  safety.onShortPress(now_ms);
  assertLevel(Reason::EStop, offline(100));

  online(100, State::EStop, Mode::Glove);
  TEST_ASSERT_TRUE(safety.onCommand(code(SerialCommand::ClearEStop)));
  TEST_ASSERT_FALSE(online(100, State::Setup, Mode::Glove).is_e_stop);
}

void test_button_pressed_at_power_on() {
  safety.setEStopButton(true);
  safety.onShortPress(now_ms);
  assertLevel(Reason::EStop, offline(100));
}

// --- Servo power ---

void test_button_with_laptop_cuts_power_until_clear() {
  TEST_ASSERT_FALSE(Output{}.is_servo_power_allowed);
  TEST_ASSERT_TRUE(online(100, State::Playing, Mode::Ai, true).is_servo_power_allowed);

  safety.setEStopButton(true);
  TEST_ASSERT_FALSE(online(LOOP_MS, State::Playing, Mode::Ai, true).is_servo_power_allowed);
  safety.onCommand(code(SerialCommand::ClearEStop));  // refused, still pressed
  TEST_ASSERT_FALSE(online(100, State::EStop, Mode::Ai).is_servo_power_allowed);

  safety.setEStopButton(false);
  TEST_ASSERT_FALSE(online(500, State::EStop, Mode::Ai).is_servo_power_allowed);
  safety.onCommand(code(SerialCommand::ClearEStop));
  TEST_ASSERT_TRUE(online(LOOP_MS, State::EStop, Mode::Ai).is_servo_power_allowed);
}

void test_button_without_laptop_cuts_power_until_release() {
  safety.setEStopButton(true);
  TEST_ASSERT_FALSE(offline(100).is_servo_power_allowed);

  safety.setEStopButton(false);
  const Output released = offline(LOOP_MS);
  TEST_ASSERT_TRUE(released.is_servo_power_allowed);
  assertLevel(Reason::WaitingForPress, released);
}

void test_button_latch_survives_restart() {
  online(100, State::Playing, Mode::Ai, true);
  safety.setEStopButton(true);
  online(100, State::EStop, Mode::Ai);
  safety.setEStopButton(false);
  online(100, State::EStop, Mode::Ai);

  start(START_MS, true, safety.getEStopLatches());
  safety.setEStopButton(false);
  const Output restarted = offline(1000);
  TEST_ASSERT_TRUE(restarted.is_e_stop);
  TEST_ASSERT_FALSE(restarted.is_servo_power_allowed);

  online(100, State::EStop, Mode::Ai);
  TEST_ASSERT_TRUE(safety.onCommand(code(SerialCommand::ClearEStop)));
  TEST_ASSERT_TRUE(online(100, State::EStop, Mode::Ai).is_servo_power_allowed);
  TEST_ASSERT_FALSE(safety.getEStopLatches().is_button);
}

void test_software_e_stop_keeps_power_unless_button_is_latched() {
  safety.onCommand(code(SerialCommand::EStop));
  const Output stopped = online(100, State::EStop, Mode::Ai);
  assertLevel(Reason::EStop, stopped);
  TEST_ASSERT_TRUE(stopped.is_servo_power_allowed);

  safety.setEStopButton(true);
  online(100, State::EStop, Mode::Ai);
  safety.setEStopButton(false);
  TEST_ASSERT_FALSE(online(100, State::EStop, Mode::Ai).is_servo_power_allowed);
}

void test_timeout_and_imu_fault_keep_power_to_level() {
  online(200, State::Playing, Mode::Ai, true);
  const Output timeout = online(ondos::COMMAND_TIMEOUT_MS + LOOP_MS, State::Playing, Mode::Ai);
  assertLevel(Reason::CommandTimeout, timeout);
  TEST_ASSERT_TRUE(timeout.is_servo_power_allowed);

  safety.setImuFault(true);
  const Output fault = online(100, State::Playing, Mode::Ai, true);
  assertLevel(Reason::Fault, fault);
  TEST_ASSERT_TRUE(fault.is_servo_power_allowed);
}

// --- Faults ---

void test_imu_fault_levels_while_active() {
  assertFollows(PlatformSource::Ai, online(200, State::Playing, Mode::Ai, true));
  safety.setImuFault(true);
  const Output output = online(100, State::Playing, Mode::Ai, true);
  assertLevel(Reason::Fault, output);
  TEST_ASSERT_EQUAL(code(Fault::Imu), code(output.fault));

  safety.setImuFault(false);
  assertFollows(PlatformSource::Ai, online(20, State::Playing, Mode::Ai, true));
}

void test_imu_fault_levels_without_laptop() {
  safety.onShortPress(now_ms);
  safety.setImuFault(true);
  assertLevel(Reason::Fault, offline(100));
}

void test_imu_fault_without_laptop_needs_a_new_press() {
  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
  safety.setImuFault(true);
  offline(100);
  safety.setImuFault(false);  // the sensor starts again by itself
  assertLevel(Reason::WaitingForPress, offline(100));

  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
}

void test_imu_fault_after_laptop_loss_needs_a_press() {
  online(200, State::Playing, Mode::Glove);
  assertFollows(PlatformSource::Glove, offline(1000));
  safety.setImuFault(true);
  offline(100);
  safety.setImuFault(false);
  assertLevel(Reason::LaptopLost, offline(100));

  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
}

void test_press_during_fault_does_not_count_after_it() {
  safety.setImuFault(true);
  safety.onShortPress(now_ms);
  offline(100);
  safety.setImuFault(false);
  assertLevel(Reason::WaitingForPress, offline(100));

  safety.onShortPress(now_ms);
  assertFollows(PlatformSource::Glove, offline(20));
}

void test_plate_stays_level_until_imu_is_calibrated() {
  safety.setImuCalibrated(false);
  const Output output = online(500, State::Playing, Mode::Ai, true);
  assertLevel(Reason::Fault, output);
  TEST_ASSERT_EQUAL(code(Fault::Calibration), code(output.fault));

  safety.setImuCalibrated(true);
  assertFollows(PlatformSource::Ai, online(20, State::Playing, Mode::Ai, true));
}

void test_motor_fault_is_reported_before_imu_fault() {
  safety.setImuFault(true);
  safety.setMotorFault(true);
  const Output output = offline(20);
  assertLevel(Reason::Fault, output);
  TEST_ASSERT_EQUAL(code(Fault::Motor), code(output.fault));
}

void test_watchdog_reset_is_reported_for_hold_time() {
  start(START_MS, true);
  TEST_ASSERT_EQUAL(code(Fault::Watchdog), code(offline(100).fault));
  TEST_ASSERT_EQUAL(code(Fault::None),
                    code(offline(SafetyManager::WATCHDOG_FAULT_HOLD_MS).fault));
}

void test_loop_stall_levels_for_hold_time() {
  online(200, State::Playing, Mode::Ai, true);
  now_ms += SafetyManager::LOOP_STALL_MS + 1;
  TEST_ASSERT_FALSE(safety.checkWatchdog(now_ms));
  const Output stalled = online(100, State::Playing, Mode::Ai, true);
  assertLevel(Reason::Fault, stalled);
  TEST_ASSERT_EQUAL(code(Fault::Watchdog), code(stalled.fault));

  safety.onCommand(code(SerialCommand::ClearEStop));  // does not end the fault
  assertLevel(Reason::Fault, online(100, State::Playing, Mode::Ai, true));
  assertFollows(PlatformSource::Ai, online(SafetyManager::WATCHDOG_FAULT_HOLD_MS,
                                           State::Playing, Mode::Ai, true));
}

void test_millis_wraparound() {
  start(UINT32_MAX - 95);
  const Output output = online(200, State::Playing, Mode::Ai, true);
  TEST_ASSERT_TRUE(now_ms < START_MS);
  TEST_ASSERT_EQUAL(code(Fault::None), code(output.fault));
  assertFollows(PlatformSource::Ai, output);
}

int main() {
  UNITY_BEGIN();
  RUN_TEST(test_power_on_levels_until_short_press);
  RUN_TEST(test_laptop_connected_follows_host_state);
  RUN_TEST(test_host_state_timeout_is_300_ms);
  RUN_TEST(test_invalid_host_state_is_not_a_heartbeat);
  RUN_TEST(test_laptop_lost_in_glove_game_keeps_following);
  RUN_TEST(test_laptop_lost_in_ai_levels_until_press);
  RUN_TEST(test_laptop_lost_while_paused_levels);
  RUN_TEST(test_laptop_back_wins);
  RUN_TEST(test_press_with_laptop_does_not_count_after_it_is_lost);
  RUN_TEST(test_press_in_the_loop_of_the_link_loss_counts);
  RUN_TEST(test_glove_lost_levels);
  RUN_TEST(test_command_timeout_is_200_ms);
  RUN_TEST(test_non_finite_target_does_not_restart_timeout);
  RUN_TEST(test_target_from_before_pause_is_not_followed);
  RUN_TEST(test_ai_target_is_not_followed_in_simple_mode);
  RUN_TEST(test_software_e_stop_locks_until_clear);
  RUN_TEST(test_plate_must_be_level_after_clear);
  RUN_TEST(test_level_means_both_axes_below_2_5_deg_and_valid);
  RUN_TEST(test_plate_not_level_after_clear_is_a_motor_fault_until_next_clear);
  RUN_TEST(test_button_without_laptop_retries_after_level_fault);
  RUN_TEST(test_imu_fault_after_clear_is_not_reported_as_motor_fault);
  RUN_TEST(test_uncalibrated_angle_does_not_count_as_level);
  RUN_TEST(test_software_e_stop_survives_restart_until_clear);
  RUN_TEST(test_calibrate_glove_is_not_a_safety_command);
  RUN_TEST(test_button_with_laptop_needs_release_and_clear);
  RUN_TEST(test_button_without_laptop_clears_on_release_and_needs_press);
  RUN_TEST(test_button_released_before_laptop_lost_stays_latched);
  RUN_TEST(test_software_e_stop_survives_laptop_loss_and_button_release);
  RUN_TEST(test_button_pressed_at_power_on);
  RUN_TEST(test_button_with_laptop_cuts_power_until_clear);
  RUN_TEST(test_button_without_laptop_cuts_power_until_release);
  RUN_TEST(test_button_latch_survives_restart);
  RUN_TEST(test_software_e_stop_keeps_power_unless_button_is_latched);
  RUN_TEST(test_timeout_and_imu_fault_keep_power_to_level);
  RUN_TEST(test_imu_fault_levels_while_active);
  RUN_TEST(test_imu_fault_levels_without_laptop);
  RUN_TEST(test_imu_fault_without_laptop_needs_a_new_press);
  RUN_TEST(test_imu_fault_after_laptop_loss_needs_a_press);
  RUN_TEST(test_press_during_fault_does_not_count_after_it);
  RUN_TEST(test_plate_stays_level_until_imu_is_calibrated);
  RUN_TEST(test_motor_fault_is_reported_before_imu_fault);
  RUN_TEST(test_watchdog_reset_is_reported_for_hold_time);
  RUN_TEST(test_loop_stall_levels_for_hold_time);
  RUN_TEST(test_millis_wraparound);
  return UNITY_END();
}
