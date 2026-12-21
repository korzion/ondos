// Pretend platform ESP32 state machine and IF-02 packet rules (dev tool, not a test fixture).
// Pure logic with no I/O and no clock of its own: time is passed in so it can be unit and golden tested.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "ondos_packets.h"
#include "ondos_rules.h"

namespace ondos::pretend {

// Firmware constants (ondos_packets.h, ondos_rules.h, PlatformController.h).
inline constexpr double kCommandTimeoutS = static_cast<double>(ondos::COMMAND_TIMEOUT_MS) / 1000.0;
inline constexpr double kHostStateTimeoutS = static_cast<double>(ondos::HOST_STATE_TIMEOUT_MS) / 1000.0;
inline constexpr double kHwMaxTiltDeg = static_cast<double>(ondos::rules::MAX_TILT_DEG_MAX);
inline constexpr double kHwMaxTiltSpeedDegS = static_cast<double>(ondos::rules::MAX_TILT_SPEED_DEG_S_MAX);
inline constexpr double kMinTiltSpeedDegS = static_cast<double>(ondos::rules::MAX_TILT_SPEED_DEG_S_MIN);
inline constexpr double kMaxDtS = 0.200;      // PlatformController::MAX_DT_MS: longer step counts as kDefaultDtS
inline constexpr double kDefaultDtS = 0.020;

inline constexpr double kGloveStatusPeriodS = 1.0;  // GloveStatusFwd is 1 Hz (IF-02)
inline constexpr double kHandCircleDeg = 6.0;       // synthetic hand tilt: circle of this radius...
inline constexpr double kHandCirclePeriodS = 4.0;   // ...once every this many seconds
inline constexpr std::int8_t kGloveRssiDbm = -55;
inline constexpr std::uint8_t kGloveBatteryPct = 87;
inline constexpr std::uint16_t kGloveFirmwareVersion = 1;
inline constexpr float kGravityAzMs2 = 9.81F;

struct HostStatePair {
  ondos::State state = ondos::State::Setup;
  ondos::Mode mode = ondos::Mode::Glove;
};

struct TiltPair {
  double x_deg = 0.0;
  double y_deg = 0.0;
};

class PretendPlatform {
 public:
  explicit PretendPlatform(bool is_glove_connected = false, bool is_verbose = false);

  // ---- bridge -> ESP32
  // Processes one unframed IF-02 serial payload. Unknown packet types, wrong sizes, or unknown enum codes are dropped.
  void on_payload(const std::vector<std::uint8_t>& payload, double now_s);
  void apply_settings(const serial::Settings& settings);

  // ---- one control step
  [[nodiscard]] bool is_laptop_connected(double now_s) const;
  [[nodiscard]] ondos::PlatformSource decide_source(double now_s) const;
  void step(double now_s);

  [[nodiscard]] double clamp(double deg) const;
  [[nodiscard]] static double slew(double current, double target, double max_step);
  [[nodiscard]] double deadzone_and_gain(double raw_deg) const;
  [[nodiscard]] static TiltPair hand_tilt(double now_s);

  // ---- ESP32 -> bridge
  [[nodiscard]] serial::PlatformState platform_state(double now_s) const;
  [[nodiscard]] serial::GloveDataFwd glove_data(std::uint16_t seq, double now_s) const;
  [[nodiscard]] static serial::GloveStatusFwd glove_status();

  // ---- inspection
  [[nodiscard]] bool is_glove_connected() const { return is_glove_connected_; }
  [[nodiscard]] bool is_e_stop() const { return is_e_stop_; }
  [[nodiscard]] ondos::PlatformSource source() const { return source_; }
  [[nodiscard]] TiltPair applied() const { return applied_; }
  [[nodiscard]] double max_tilt_deg() const { return max_tilt_deg_; }
  [[nodiscard]] double max_tilt_speed_deg_s() const { return max_tilt_speed_deg_s_; }
  [[nodiscard]] double glove_gain() const { return glove_gain_; }
  [[nodiscard]] double glove_deadzone_deg() const { return glove_deadzone_deg_; }
  [[nodiscard]] std::size_t rejected_targets() const { return rejected_targets_; }
  [[nodiscard]] const std::map<std::string, std::size_t>& received() const { return received_; }

 private:
  void on_host_state(const std::vector<std::uint8_t>& payload, double now_s);
  void on_target_tilt(const std::vector<std::uint8_t>& payload, double now_s);
  void on_settings(const std::vector<std::uint8_t>& payload);
  void on_command(const std::vector<std::uint8_t>& payload);
  void on_warning(const std::vector<std::uint8_t>& payload);
  void on_inject_glove_data(const std::vector<std::uint8_t>& payload);

  bool is_glove_connected_ = false;
  bool is_verbose_ = false;

  double max_tilt_deg_ = static_cast<double>(ondos::rules::MAX_TILT_DEG_DEFAULT);
  double max_tilt_speed_deg_s_ = static_cast<double>(ondos::rules::MAX_TILT_SPEED_DEG_S_DEFAULT);
  double glove_gain_ = static_cast<double>(ondos::rules::GLOVE_GAIN_DEFAULT);
  double glove_deadzone_deg_ = static_cast<double>(ondos::rules::GLOVE_DEADZONE_DEG_DEFAULT);

  std::optional<HostStatePair> host_state_;
  std::optional<double> last_host_state_s_;
  TiltPair target_{};
  std::optional<double> last_target_s_;  // empty = no target to follow (also cleared on any safe state)
  bool is_e_stop_ = false;
  TiltPair applied_{};
  ondos::PlatformSource source_ = ondos::PlatformSource::None;
  std::optional<double> last_step_s_;

  std::map<std::string, std::size_t> received_;
  std::size_t rejected_targets_ = 0;
};

}  // namespace ondos::pretend
