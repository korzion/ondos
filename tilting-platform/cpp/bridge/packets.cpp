#include "packets.h"

#include <cmath>
#include <stdexcept>
#include <string>

namespace ondos::bridge {
namespace {

std::invalid_argument unknown_value(const char* what) {
  return std::invalid_argument(std::string("no packet code for this ") + what);
}

std::uint8_t byte_of(ondos::State state) { return static_cast<std::uint8_t>(state); }
std::uint8_t byte_of(ondos::Mode mode) { return static_cast<std::uint8_t>(mode); }
std::uint8_t byte_of(ondos::WarningKind kind) { return static_cast<std::uint8_t>(kind); }
std::uint8_t byte_of(ondos::SerialCommand command) { return static_cast<std::uint8_t>(command); }

}  // namespace

ondos::State wire_state(msg::State state) {
  switch (state) {
    case msg::State::kSetup:
      return ondos::State::Setup;
    case msg::State::kReady:
      return ondos::State::Ready;
    case msg::State::kPlaying:
      return ondos::State::Playing;
    case msg::State::kPaused:
      return ondos::State::Paused;
    case msg::State::kFinished:
      return ondos::State::Finished;
    case msg::State::kEStop:
      return ondos::State::EStop;
  }
  throw unknown_value("state");
}

ondos::Mode wire_mode(msg::Mode mode) {
  switch (mode) {
    case msg::Mode::kGlove:
      return ondos::Mode::Glove;
    case msg::Mode::kAi:
      return ondos::Mode::Ai;
    case msg::Mode::kSimple:
      return ondos::Mode::Simple;
  }
  throw unknown_value("mode");
}

ondos::WarningKind wire_warning_kind(msg::WarningKind kind) {
  switch (kind) {
    case msg::WarningKind::kNotMoving:
      return ondos::WarningKind::NotMoving;
    case msg::WarningKind::kAwayFromExit:
      return ondos::WarningKind::AwayFromExit;
  }
  throw unknown_value("warning kind");
}

std::optional<msg::Mode> mode_from_wire(std::uint8_t code) {
  switch (static_cast<ondos::Mode>(code)) {
    case ondos::Mode::Glove:
      return msg::Mode::kGlove;
    case ondos::Mode::Ai:
      return msg::Mode::kAi;
    case ondos::Mode::Simple:
      return msg::Mode::kSimple;
  }
  return std::nullopt;
}

std::optional<msg::PlatformSource> source_from_wire(std::uint8_t code) {
  switch (static_cast<ondos::PlatformSource>(code)) {
    case ondos::PlatformSource::None:
      return msg::PlatformSource::kNone;
    case ondos::PlatformSource::Glove:
      return msg::PlatformSource::kGlove;
    case ondos::PlatformSource::Ai:
      return msg::PlatformSource::kAi;
    case ondos::PlatformSource::Simple:
      return msg::PlatformSource::kSimple;
  }
  return std::nullopt;
}

std::optional<msg::Fault> fault_from_wire(std::uint8_t code) {
  switch (static_cast<ondos::Fault>(code)) {
    case ondos::Fault::None:
      return msg::Fault::kNone;
    case ondos::Fault::Motor:
      return msg::Fault::kMotor;
    case ondos::Fault::Imu:
      return msg::Fault::kImu;
    case ondos::Fault::Power:
      return msg::Fault::kPower;
    case ondos::Fault::Serial:
      return msg::Fault::kSerial;
    case ondos::Fault::Watchdog:
      return msg::Fault::kWatchdog;
    case ondos::Fault::Calibration:
      return msg::Fault::kCalibration;
  }
  return std::nullopt;
}

serial::HostState host_state_packet(msg::State state, msg::Mode mode) {
  serial::HostState packet{};
  packet.state = byte_of(wire_state(state));
  packet.mode = byte_of(wire_mode(mode));
  return packet;
}

serial::TargetTilt target_tilt_packet(double target_tilt_x_deg, double target_tilt_y_deg) {
  serial::TargetTilt packet{};
  packet.target_tilt_x_deg = static_cast<float>(target_tilt_x_deg);
  packet.target_tilt_y_deg = static_cast<float>(target_tilt_y_deg);
  return packet;
}

serial::Warning warning_packet(msg::WarningKind kind, double intensity_pct) {
  serial::Warning packet{};
  packet.kind = byte_of(wire_warning_kind(kind));
  packet.intensity_pct = static_cast<std::uint8_t>(std::nearbyint(intensity_pct));
  return packet;
}

serial::Command command_packet(ondos::SerialCommand command) {
  serial::Command packet{};
  packet.cmd = byte_of(command);
  return packet;
}

std::optional<msg::PlatformState> platform_state_message(const serial::PlatformState& packet) {
  const auto source = source_from_wire(packet.source);
  const auto mode = mode_from_wire(packet.mode);
  const auto fault = fault_from_wire(packet.fault);
  if (!source || !mode || !fault) {
    return std::nullopt;
  }
  msg::PlatformState state;
  state.tilt_x_deg = static_cast<double>(packet.tilt_x_deg);
  state.tilt_y_deg = static_cast<double>(packet.tilt_y_deg);
  state.applied_tilt_x_deg = static_cast<double>(packet.applied_tilt_x_deg);
  state.applied_tilt_y_deg = static_cast<double>(packet.applied_tilt_y_deg);
  state.source = *source;
  state.mode = *mode;
  state.mode_button_presses = static_cast<int>(packet.mode_button_presses);
  state.is_e_stop = packet.is_e_stop != 0;
  state.is_laptop_connected = packet.is_laptop_connected != 0;
  state.is_glove_connected = packet.is_glove_connected != 0;
  state.fault = *fault;
  return state;
}

msg::GloveState glove_state_message(const serial::GloveDataFwd& data, const serial::GloveStatusFwd& status) {
  msg::GloveState state;
  state.hand_tilt_x_deg = static_cast<double>(data.hand_tilt_x_deg);
  state.hand_tilt_y_deg = static_cast<double>(data.hand_tilt_y_deg);
  state.ax_m_s2 = static_cast<double>(data.ax_m_s2);
  state.ay_m_s2 = static_cast<double>(data.ay_m_s2);
  state.az_m_s2 = static_cast<double>(data.az_m_s2);
  state.gx_deg_s = static_cast<double>(data.gx_deg_s);
  state.gy_deg_s = static_cast<double>(data.gy_deg_s);
  state.gz_deg_s = static_cast<double>(data.gz_deg_s);
  state.battery_pct = status.battery_pct;
  state.rssi_dbm = data.rssi_dbm;
  state.is_calibrated = data.is_calibrated != 0;
  state.is_connected = true;
  state.firmware_version = status.firmware_version;
  return state;
}

}  // namespace ondos::bridge
