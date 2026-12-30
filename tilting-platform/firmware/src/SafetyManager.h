#pragma once

#include <cstdint>

#include "../../../shared/firmware/include/ondos_packets.h"

namespace ondos {

// Decides every loop which source the platform may follow, or that it must hold
// level (A.5, A.8, IF-02 "ESP32 behaviour", A-R5). It owns the command and
// HostState timeouts, the E-stop, the active fault and the glove rules without
// the laptop. It never moves the servos.
//
// No Arduino calls: time and inputs are passed in, so it is tested on the host.
class SafetyManager {
 public:
  // Why the platform holds level (None = it follows a source).
  enum class SafeReason : uint8_t {
    None,
    NotPlaying,
    EStop,
    Fault,
    LevelAfterClear,
    CommandTimeout,
    GloveLost,
    LaptopLost,
    WaitingForPress,
  };

  struct Output {
    PlatformSource source = PlatformSource::None;  // None = hold level
    SafeReason reason = SafeReason::WaitingForPress;
    State state = State::NoLaptop;  // HostState, or e_stop / no_laptop
    Mode mode = Mode::Glove;
    Fault fault = Fault::None;  // highest active fault
    bool is_e_stop = false;
    bool is_laptop_connected = false;
    // Off while the E-stop button is latched, or when the plate did not become
    // level (A.8). A software E-stop, a timeout or another fault does not turn it
    // off: the servos need power to hold level.
    bool is_servo_power_allowed = false;
  };

  // The E-stops that must stay active over a restart.
  struct EStopLatches {
    bool is_button = false;
    bool is_software = false;
  };

  // ASSUMPTION: not in the spec. Half of COMMAND_TIMEOUT_MS, so a slow loop is
  // reported before it can delay the command timeout much.
  static constexpr uint32_t LOOP_STALL_MS = 100;

  // ASSUMPTION: not in the spec. Long enough for GameManager (max delay of
  // platform/state: 200 ms) to see fault = watchdog and pause the game.
  static constexpr uint32_t WATCHDOG_FAULT_HOLD_MS = 2000;

  // "Level" after clear_e_stop: both axes below this angle. The strings that hold the
  // plate stretch: with level outputs it rests up to about 2 deg off.
  static constexpr float LEVEL_TILT_DEG = 2.5f;

  // ASSUMPTION: not in the spec. Twice the 1 s of A-R5. A plate that is still
  // not level this long after an E-stop was cleared is a motor fault (A.8). It
  // stays until the next E-stop is cleared: without servo power the plate could
  // swing through level, which must not turn the power on again.
  static constexpr uint32_t LEVEL_TIMEOUT_MS = 2000;

  // Call at the end of setup(): the loop-stall check starts here.
  // saved_latches: the E-stops from before the restart.
  void begin(uint32_t now_ms, bool was_reset_by_watchdog, EStopLatches saved_latches);

  // --- Inputs from SerialHandler (IF-02) ---

  // The laptop heartbeat. Returns false for codes outside the IF-02 tables;
  // such a frame does not count as a heartbeat.
  bool onHostState(uint8_t state, uint8_t mode, uint32_t now_ms);

  // Returns false for a non-finite target, which does not restart the command
  // timeout. Pass the target to PlatformController only when this is true.
  bool onTargetTilt(float target_x_deg, float target_y_deg, uint32_t now_ms);

  // Handles e_stop and clear_e_stop. Returns false if clear_e_stop is refused
  // (button still pressed) or the command is not a safety command.
  bool onCommand(uint8_t command);

  // --- Inputs from the hardware and the other classes, every loop ---

  void setEStopButton(bool is_pressed);  // debounced
  void setGloveConnected(bool is_connected);
  // Measured tilt (IMU). An invalid reading never counts as level.
  void setPlateTilt(float tilt_x_deg, float tilt_y_deg, bool is_valid);
  void setMotorFault(bool is_active);
  void setImuFault(bool is_active);
  // Until then fault = calibration: the measured angle cannot be trusted.
  void setImuCalibrated(bool is_calibrated);

  // One short press of the mode button. Ignored during an E-stop or a fault.
  void onShortPress(uint32_t now_ms);

  // --- Methods of the design document (A.5) ---

  void triggerEStop();

  // True when there is no valid TargetTilt younger than COMMAND_TIMEOUT_MS.
  bool checkCommandTimeout(uint32_t now_ms) const;

  // Call first in every loop. Returns false and sets fault = watchdog when the
  // loop came back after more than LOOP_STALL_MS.
  bool checkWatchdog(uint32_t now_ms);

  // Computes the decision for this loop. Call after all inputs.
  Output update(uint32_t now_ms);

  bool isLaptopConnected(uint32_t now_ms) const;
  bool isEStopActive() const { return is_button_latched_ || is_software_e_stop_; }
  EStopLatches getEStopLatches() const { return {is_button_latched_, is_software_e_stop_}; }

 private:
  void updateLaptopLink(uint32_t now_ms);
  void releaseButtonLatchOffline();
  void expireWatchdogFault(uint32_t now_ms);
  void updateLevelAfterClear(uint32_t now_ms);
  void forgetStandaloneGlove();
  bool clearEStop();
  void startLevelAfterClear();

  Output decide(uint32_t now_ms);
  Output decideWithLaptop(uint32_t now_ms);
  Output decideWithoutLaptop();
  Output followGloveIfConnected();
  Output enterSafeState(SafeReason reason);
  static Output follow(PlatformSource source);

  bool isStandaloneGlove() const;
  State getState() const;
  Fault getFault() const;

  // Laptop link
  bool has_host_state_ = false;
  bool is_laptop_connected_ = false;
  uint32_t last_host_state_ms_ = 0;
  State host_state_ = State::Setup;
  Mode host_mode_ = Mode::Glove;

  // Command timeout
  bool has_target_ = false;
  uint32_t last_target_ms_ = 0;

  // Glove without the laptop
  bool keeps_glove_after_loss_ = false;  // laptop lost during a glove game
  bool was_pressed_offline_ = false;

  // E-stop: without the laptop a button release clears only the button latch;
  // a software E-stop always needs clear_e_stop (decision in #27). A release
  // before the laptop was lost does not count: the servo power must not come
  // back without a new action at the button.
  bool is_button_pressed_ = false;
  bool was_button_released_ = false;  // since the last update()
  bool is_button_latched_ = false;
  bool is_software_e_stop_ = false;
  bool must_level_first_ = false;
  uint32_t level_wait_since_ms_ = 0;

  bool is_glove_connected_ = false;
  bool is_plate_level_ = false;

  // Faults
  bool has_motor_fault_ = false;
  bool has_level_fault_ = false;  // reported as a motor fault, latched
  bool has_imu_fault_ = false;
  bool is_imu_calibrated_ = false;
  bool has_watchdog_fault_ = false;
  uint32_t watchdog_fault_since_ms_ = 0;
  uint32_t last_loop_ms_ = 0;
};

}  // namespace ondos
