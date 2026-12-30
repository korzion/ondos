#include "SafetyManager.h"

#include <cmath>

namespace ondos {

void SafetyManager::begin(uint32_t now_ms, bool was_reset_by_watchdog,
                          EStopLatches saved_latches) {
  *this = SafetyManager{};
  is_button_latched_ = saved_latches.is_button;
  is_software_e_stop_ = saved_latches.is_software;
  has_watchdog_fault_ = was_reset_by_watchdog;
  watchdog_fault_since_ms_ = now_ms;
  last_loop_ms_ = now_ms;
}

bool SafetyManager::onHostState(uint8_t state, uint8_t mode, uint32_t now_ms) {
  // no_laptop exists only in GameInfo (IF-01); the bridge never sends it.
  if (state > static_cast<uint8_t>(State::EStop) ||
      mode > static_cast<uint8_t>(Mode::Simple)) {
    return false;
  }

  const Mode new_mode = static_cast<Mode>(mode);
  if (new_mode != host_mode_) {
    has_target_ = false;  // a target of the old mode must not be followed
  }
  host_state_ = static_cast<State>(state);
  host_mode_ = new_mode;
  has_host_state_ = true;
  last_host_state_ms_ = now_ms;
  return true;
}

bool SafetyManager::onTargetTilt(float target_x_deg, float target_y_deg, uint32_t now_ms) {
  if (!std::isfinite(target_x_deg) || !std::isfinite(target_y_deg)) {
    return false;
  }
  has_target_ = true;
  last_target_ms_ = now_ms;
  return true;
}

bool SafetyManager::onCommand(uint8_t command) {
  switch (static_cast<SerialCommand>(command)) {
    case SerialCommand::EStop:
      triggerEStop();
      return true;
    case SerialCommand::ClearEStop:
      return clearEStop();
    default:
      return false;
  }
}

void SafetyManager::setEStopButton(bool is_pressed) {
  if (is_button_pressed_ && !is_pressed) {
    was_button_released_ = true;
  }
  is_button_pressed_ = is_pressed;
  if (is_pressed) {
    is_button_latched_ = true;
    forgetStandaloneGlove();
  }
}

void SafetyManager::setGloveConnected(bool is_connected) { is_glove_connected_ = is_connected; }

void SafetyManager::setPlateTilt(float tilt_x_deg, float tilt_y_deg, bool is_valid) {
  is_plate_level_ = is_valid && std::fabs(tilt_x_deg) < LEVEL_TILT_DEG &&
                    std::fabs(tilt_y_deg) < LEVEL_TILT_DEG;
}

void SafetyManager::setMotorFault(bool is_active) { has_motor_fault_ = is_active; }

void SafetyManager::setImuFault(bool is_active) { has_imu_fault_ = is_active; }

void SafetyManager::setImuCalibrated(bool is_calibrated) { is_imu_calibrated_ = is_calibrated; }

void SafetyManager::onShortPress(uint32_t now_ms) {
  // First, so that a link loss found later in this loop does not forget the press.
  updateLaptopLink(now_ms);
  // With the laptop a press is only a mode request; GameManager decides.
  if (is_laptop_connected_) {
    return;
  }
  // The glove must not start by itself when the E-stop or the fault ends.
  if (isEStopActive() || getFault() != Fault::None) {
    return;
  }
  was_pressed_offline_ = true;
}

void SafetyManager::triggerEStop() {
  is_software_e_stop_ = true;
  forgetStandaloneGlove();
}

bool SafetyManager::clearEStop() {
  if (is_button_pressed_) {
    return false;
  }
  if (isEStopActive()) {
    startLevelAfterClear();
  }
  is_button_latched_ = false;
  is_software_e_stop_ = false;
  return true;
}

void SafetyManager::startLevelAfterClear() {
  must_level_first_ = true;
  has_level_fault_ = false;
}

// Unsigned subtraction keeps every elapsed time right when millis() wraps.
bool SafetyManager::checkCommandTimeout(uint32_t now_ms) const {
  return !has_target_ || now_ms - last_target_ms_ >= COMMAND_TIMEOUT_MS;
}

bool SafetyManager::checkWatchdog(uint32_t now_ms) {
  const bool is_stalled = now_ms - last_loop_ms_ > LOOP_STALL_MS;
  last_loop_ms_ = now_ms;
  if (is_stalled) {
    has_watchdog_fault_ = true;
    watchdog_fault_since_ms_ = now_ms;
  }
  return !is_stalled;
}

bool SafetyManager::isLaptopConnected(uint32_t now_ms) const {
  return has_host_state_ && now_ms - last_host_state_ms_ < HOST_STATE_TIMEOUT_MS;
}

SafetyManager::Output SafetyManager::update(uint32_t now_ms) {
  updateLaptopLink(now_ms);
  releaseButtonLatchOffline();
  expireWatchdogFault(now_ms);
  updateLevelAfterClear(now_ms);
  if (getFault() != Fault::None) {
    forgetStandaloneGlove();  // the glove must not start by itself when the fault ends
  }

  Output output = decide(now_ms);
  output.state = getState();
  output.mode = isStandaloneGlove() ? Mode::Glove : host_mode_;
  output.fault = getFault();
  output.is_e_stop = isEStopActive();
  output.is_laptop_connected = is_laptop_connected_;
  output.is_servo_power_allowed = !is_button_latched_ && !has_level_fault_;
  return output;
}

void SafetyManager::updateLaptopLink(uint32_t now_ms) {
  const bool was_connected = is_laptop_connected_;
  is_laptop_connected_ = isLaptopConnected(now_ms);
  if (is_laptop_connected_ == was_connected) {
    return;
  }

  forgetStandaloneGlove();
  if (was_connected) {
    keeps_glove_after_loss_ =
        host_state_ == State::Playing && host_mode_ == Mode::Glove && !isEStopActive();
  }
}

void SafetyManager::releaseButtonLatchOffline() {
  const bool was_released = was_button_released_;
  was_button_released_ = false;
  if (is_laptop_connected_ || is_button_pressed_ || !was_released) {
    return;
  }
  is_button_latched_ = false;
  // With a software E-stop, clear_e_stop starts it.
  if (!is_software_e_stop_) {
    startLevelAfterClear();
  }
}

void SafetyManager::expireWatchdogFault(uint32_t now_ms) {
  if (now_ms - watchdog_fault_since_ms_ >= WATCHDOG_FAULT_HOLD_MS) {
    has_watchdog_fault_ = false;
  }
}

void SafetyManager::updateLevelAfterClear(uint32_t now_ms) {
  // Without a trusted angle the plate can be neither level nor a motor fault.
  const bool can_check_level = !isEStopActive() && !has_imu_fault_ && is_imu_calibrated_;
  if (can_check_level && is_plate_level_ && !has_level_fault_) {
    must_level_first_ = false;
  }
  if (!must_level_first_ || !can_check_level) {
    level_wait_since_ms_ = now_ms;
  }
  if (now_ms - level_wait_since_ms_ >= LEVEL_TIMEOUT_MS) {
    has_level_fault_ = true;
  }
}

void SafetyManager::forgetStandaloneGlove() {
  keeps_glove_after_loss_ = false;
  was_pressed_offline_ = false;
}

SafetyManager::Output SafetyManager::decide(uint32_t now_ms) {
  if (isEStopActive()) {
    return enterSafeState(SafeReason::EStop);
  }
  if (getFault() != Fault::None) {
    return enterSafeState(SafeReason::Fault);
  }
  if (must_level_first_) {
    return enterSafeState(SafeReason::LevelAfterClear);
  }
  return is_laptop_connected_ ? decideWithLaptop(now_ms) : decideWithoutLaptop();
}

SafetyManager::Output SafetyManager::decideWithLaptop(uint32_t now_ms) {
  if (host_state_ != State::Playing) {
    return enterSafeState(SafeReason::NotPlaying);
  }
  if (host_mode_ == Mode::Glove) {
    return followGloveIfConnected();
  }
  if (checkCommandTimeout(now_ms)) {
    return enterSafeState(SafeReason::CommandTimeout);
  }
  return follow(host_mode_ == Mode::Ai ? PlatformSource::Ai : PlatformSource::Simple);
}

SafetyManager::Output SafetyManager::decideWithoutLaptop() {
  if (isStandaloneGlove()) {
    return followGloveIfConnected();
  }
  return enterSafeState(has_host_state_ ? SafeReason::LaptopLost : SafeReason::WaitingForPress);
}

SafetyManager::Output SafetyManager::followGloveIfConnected() {
  return is_glove_connected_ ? follow(PlatformSource::Glove)
                             : enterSafeState(SafeReason::GloveLost);
}

SafetyManager::Output SafetyManager::enterSafeState(SafeReason reason) {
  has_target_ = false;  // a target from before the safe state must not be followed after it
  Output output;
  output.reason = reason;
  return output;
}

SafetyManager::Output SafetyManager::follow(PlatformSource source) {
  Output output;
  output.source = source;
  output.reason = SafeReason::None;
  return output;
}

bool SafetyManager::isStandaloneGlove() const {
  return !is_laptop_connected_ && (keeps_glove_after_loss_ || was_pressed_offline_);
}

State SafetyManager::getState() const {
  if (isEStopActive()) {
    return State::EStop;
  }
  return is_laptop_connected_ ? host_state_ : State::NoLaptop;
}

// Highest first, in the order of the IF-02 fault list.
Fault SafetyManager::getFault() const {
  if (has_motor_fault_ || has_level_fault_) {
    return Fault::Motor;
  }
  if (has_imu_fault_) {
    return Fault::Imu;
  }
  if (has_watchdog_fault_) {
    return Fault::Watchdog;
  }
  return is_imu_calibrated_ ? Fault::None : Fault::Calibration;
}

}  // namespace ondos
