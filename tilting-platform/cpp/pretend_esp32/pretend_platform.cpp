#include "pretend_platform.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <iostream>
#include <string_view>

namespace ondos::pretend {
namespace {

constexpr double kPi = 3.14159265358979323846;

template <typename Packet>
std::optional<Packet> unpack_packet(const std::vector<std::uint8_t>& payload) {
  Packet packet{};
  if (payload.size() != sizeof(Packet) || payload.front() != packet.msg_type) {
    return std::nullopt;
  }
  std::memcpy(&packet, payload.data(), sizeof(Packet));
  return packet;
}

std::optional<ondos::State> state_from_code(std::uint8_t code) {
  switch (static_cast<ondos::State>(code)) {
    case ondos::State::Setup:
    case ondos::State::Ready:
    case ondos::State::Playing:
    case ondos::State::Paused:
    case ondos::State::Finished:
    case ondos::State::EStop:
    case ondos::State::NoLaptop:
      return static_cast<ondos::State>(code);
  }
  return std::nullopt;
}

std::optional<ondos::Mode> mode_from_code(std::uint8_t code) {
  switch (static_cast<ondos::Mode>(code)) {
    case ondos::Mode::Glove:
    case ondos::Mode::Ai:
    case ondos::Mode::Simple:
      return static_cast<ondos::Mode>(code);
  }
  return std::nullopt;
}

std::optional<ondos::WarningKind> warning_kind_from_code(std::uint8_t code) {
  switch (static_cast<ondos::WarningKind>(code)) {
    case ondos::WarningKind::NotMoving:
    case ondos::WarningKind::AwayFromExit:
      return static_cast<ondos::WarningKind>(code);
  }
  return std::nullopt;
}

std::optional<ondos::SerialCommand> command_from_code(std::uint8_t code) {
  switch (static_cast<ondos::SerialCommand>(code)) {
    case ondos::SerialCommand::EStop:
    case ondos::SerialCommand::ClearEStop:
    case ondos::SerialCommand::CalibrateGlove:
      return static_cast<ondos::SerialCommand>(code);
  }
  return std::nullopt;
}

std::string_view source_name(ondos::PlatformSource source) {
  switch (source) {
    case ondos::PlatformSource::None:
      return "none";
    case ondos::PlatformSource::Glove:
      return "glove";
    case ondos::PlatformSource::Ai:
      return "ai";
    case ondos::PlatformSource::Simple:
      return "simple";
  }
  return "none";
}

std::string_view command_name(ondos::SerialCommand cmd) {
  switch (cmd) {
    case ondos::SerialCommand::EStop:
      return "e_stop";
    case ondos::SerialCommand::ClearEStop:
      return "clear_e_stop";
    case ondos::SerialCommand::CalibrateGlove:
      return "calibrate_glove";
  }
  return "unknown";
}

std::string_view warning_name(ondos::WarningKind kind) {
  switch (kind) {
    case ondos::WarningKind::NotMoving:
      return "not_moving";
    case ondos::WarningKind::AwayFromExit:
      return "away_from_exit";
  }
  return "unknown";
}

}  // namespace

PretendPlatform::PretendPlatform(bool is_glove_connected, bool is_verbose)
    : is_glove_connected_(is_glove_connected), is_verbose_(is_verbose) {}

void PretendPlatform::on_payload(const std::vector<std::uint8_t>& payload, double now_s) {
  if (payload.empty()) {
    return;
  }

  const std::uint8_t msg_type = payload.front();
  if (msg_type == serial::MSG_HOST_STATE) {
    const auto packet = unpack_packet<serial::HostState>(payload);
    if (!packet) {
      return;
    }
    const auto state = state_from_code(packet->state);
    const auto mode = mode_from_code(packet->mode);
    if (!state || !mode) {
      return;
    }
    ++received_["HostState"];
    if (is_verbose_) {
      std::clog << "pretend_esp32: got HostState state=" << static_cast<int>(packet->state)
                << " mode=" << static_cast<int>(packet->mode) << '\n';
    }
    host_state_ = HostStatePair{*state, *mode};
    last_host_state_s_ = now_s;
    return;
  }

  if (msg_type == serial::MSG_TARGET_TILT) {
    const auto packet = unpack_packet<serial::TargetTilt>(payload);
    if (!packet) {
      return;
    }
    ++received_["TargetTilt"];
    const double x = static_cast<double>(packet->target_tilt_x_deg);
    const double y = static_cast<double>(packet->target_tilt_y_deg);
    if (is_verbose_) {
      std::clog << "pretend_esp32: got TargetTilt x=" << x << " y=" << y << '\n';
    }
    if (!std::isfinite(x) || !std::isfinite(y)) {
      ++rejected_targets_;  // does not restart the command timeout (SafetyManager::onTargetTilt)
      return;
    }
    target_ = TiltPair{x, y};
    last_target_s_ = now_s;
    return;
  }

  if (msg_type == serial::MSG_SETTINGS) {
    const auto packet = unpack_packet<serial::Settings>(payload);
    if (!packet) {
      return;
    }
    ++received_["Settings"];
    if (is_verbose_) {
      std::clog << "pretend_esp32: got Settings\n";
    }
    apply_settings(*packet);
    return;
  }

  if (msg_type == serial::MSG_COMMAND) {
    const auto packet = unpack_packet<serial::Command>(payload);
    if (!packet) {
      return;
    }
    const auto cmd = command_from_code(packet->cmd);
    if (!cmd) {
      return;
    }
    ++received_["Command"];
    if (*cmd == ondos::SerialCommand::EStop) {
      is_e_stop_ = true;
    } else if (*cmd == ondos::SerialCommand::ClearEStop) {
      is_e_stop_ = false;
    }
    if (is_verbose_) {
      std::clog << "pretend_esp32: command " << command_name(*cmd) << '\n';
    }
    return;
  }

  if (msg_type == serial::MSG_WARNING) {
    const auto packet = unpack_packet<serial::Warning>(payload);
    if (!packet) {
      return;
    }
    const auto kind = warning_kind_from_code(packet->kind);
    if (!kind) {
      return;
    }
    ++received_["Warning"];
    if (is_verbose_) {
      std::clog << "pretend_esp32: warning " << warning_name(*kind) << ' '
                << static_cast<int>(packet->intensity_pct) << "%\n";
    }
    return;
  }

  if (msg_type == serial::MSG_INJECT_GLOVE_DATA) {
    const auto packet = unpack_packet<serial::InjectGloveData>(payload);
    if (!packet) {
      return;
    }
    ++received_["InjectGloveData"];
    if (is_verbose_) {
      std::clog << "pretend_esp32: got InjectGloveData seq=" << packet->seq << '\n';
    }
    return;
  }
}

void PretendPlatform::apply_settings(const serial::Settings& settings) {
  const double before_tilt = max_tilt_deg_;
  const double before_speed = max_tilt_speed_deg_s_;

  const double tilt = static_cast<double>(settings.max_tilt_deg);
  if (std::isfinite(tilt) && tilt >= 0.0) {
    max_tilt_deg_ = std::min(tilt, kHwMaxTiltDeg);
  }

  const double speed = static_cast<double>(settings.max_tilt_speed_deg_s);
  if (std::isfinite(speed) && speed > 0.0) {
    max_tilt_speed_deg_s_ = std::clamp(speed, kMinTiltSpeedDegS, kHwMaxTiltSpeedDegS);
  }

  const double gain = static_cast<double>(settings.glove_gain);
  if (std::isfinite(gain) && gain >= 0.0) {
    glove_gain_ = gain;
  }

  const double deadzone = static_cast<double>(settings.glove_deadzone_deg);
  if (std::isfinite(deadzone) && deadzone >= 0.0) {
    glove_deadzone_deg_ = deadzone;
  }

  const bool is_first_settings = received_["Settings"] == 1;
  if (is_verbose_ && (max_tilt_deg_ != before_tilt || max_tilt_speed_deg_s_ != before_speed || is_first_settings)) {
    std::clog << "pretend_esp32: settings max_tilt_deg=" << std::fixed << std::setprecision(1) << max_tilt_deg_
              << " max_tilt_speed_deg_s=" << std::setprecision(0) << max_tilt_speed_deg_s_ << '\n';
  }
}

bool PretendPlatform::is_laptop_connected(double now_s) const {
  return last_host_state_s_.has_value() && (now_s - *last_host_state_s_) < kHostStateTimeoutS;
}

ondos::PlatformSource PretendPlatform::decide_source(double now_s) const {
  if (is_e_stop_ || !is_laptop_connected(now_s) || !host_state_.has_value()) {
    return ondos::PlatformSource::None;
  }
  if (host_state_->state != ondos::State::Playing) {
    return ondos::PlatformSource::None;
  }
  if (host_state_->mode == ondos::Mode::Glove) {
    return is_glove_connected_ ? ondos::PlatformSource::Glove : ondos::PlatformSource::None;
  }
  if (!last_target_s_.has_value() || (now_s - *last_target_s_) >= kCommandTimeoutS) {
    return ondos::PlatformSource::None;
  }
  return host_state_->mode == ondos::Mode::Ai ? ondos::PlatformSource::Ai : ondos::PlatformSource::Simple;
}

void PretendPlatform::step(double now_s) {
  double dt_s = last_step_s_.has_value() ? (now_s - *last_step_s_) : 0.0;
  if (dt_s > kMaxDtS) {
    dt_s = kDefaultDtS;
  }
  last_step_s_ = now_s;

  const ondos::PlatformSource next_source = decide_source(now_s);
  if (is_verbose_ && next_source != source_) {
    std::clog << "pretend_esp32: source " << source_name(source_) << " -> " << source_name(next_source) << '\n';
  }
  source_ = next_source;
  if (source_ == ondos::PlatformSource::None) {
    last_target_s_.reset();  // a target from before a safe state is not followed after it
  }

  if (is_e_stop_) {
    applied_ = TiltPair{0.0, 0.0};  // levels at once (PlatformController::mustLevelAtOnce)
    return;
  }

  TiltPair desired{0.0, 0.0};
  if (source_ == ondos::PlatformSource::Glove) {
    const TiltPair hand = hand_tilt(now_s);
    desired = TiltPair{deadzone_and_gain(hand.x_deg), deadzone_and_gain(hand.y_deg)};
  } else if (source_ == ondos::PlatformSource::Ai || source_ == ondos::PlatformSource::Simple) {
    desired = target_;
  }

  const double max_step = max_tilt_speed_deg_s_ * dt_s;
  applied_.x_deg = slew(applied_.x_deg, clamp(desired.x_deg), max_step);
  applied_.y_deg = slew(applied_.y_deg, clamp(desired.y_deg), max_step);
}

double PretendPlatform::clamp(double deg) const { return std::clamp(deg, -max_tilt_deg_, max_tilt_deg_); }

double PretendPlatform::slew(double current, double target, double max_step) {
  return current + std::clamp(target - current, -max_step, max_step);
}

double PretendPlatform::deadzone_and_gain(double raw_deg) const {
  if (std::abs(raw_deg) <= glove_deadzone_deg_) {
    return 0.0;
  }
  const double shifted = raw_deg > 0.0 ? (raw_deg - glove_deadzone_deg_) : (raw_deg + glove_deadzone_deg_);
  return shifted * glove_gain_;
}

TiltPair PretendPlatform::hand_tilt(double now_s) {
  const double angle = 2.0 * kPi * now_s / kHandCirclePeriodS;
  return TiltPair{kHandCircleDeg * std::cos(angle), kHandCircleDeg * std::sin(angle)};
}

serial::PlatformState PretendPlatform::platform_state(double now_s) const {
  const bool connected = is_laptop_connected(now_s);
  const ondos::Mode mode = (connected && host_state_.has_value()) ? host_state_->mode : ondos::Mode::Glove;

  serial::PlatformState packet{};
  packet.tilt_x_deg = static_cast<float>(applied_.x_deg);  // no IMU: measured = applied
  packet.tilt_y_deg = static_cast<float>(applied_.y_deg);
  packet.applied_tilt_x_deg = static_cast<float>(applied_.x_deg);
  packet.applied_tilt_y_deg = static_cast<float>(applied_.y_deg);
  packet.source = static_cast<std::uint8_t>(source_);
  packet.mode = static_cast<std::uint8_t>(mode);
  packet.mode_button_presses = 0;
  packet.is_e_stop = is_e_stop_ ? 1 : 0;
  packet.is_laptop_connected = connected ? 1 : 0;
  packet.is_glove_connected = is_glove_connected_ ? 1 : 0;
  packet.fault = static_cast<std::uint8_t>(ondos::Fault::None);
  return packet;
}

serial::GloveDataFwd PretendPlatform::glove_data(std::uint16_t seq, double now_s) const {
  const TiltPair hand = hand_tilt(now_s);
  serial::GloveDataFwd packet{};
  packet.seq = seq;
  packet.hand_tilt_x_deg = static_cast<float>(hand.x_deg);
  packet.hand_tilt_y_deg = static_cast<float>(hand.y_deg);
  packet.ax_m_s2 = 0.0F;
  packet.ay_m_s2 = 0.0F;
  packet.az_m_s2 = kGravityAzMs2;
  packet.gx_deg_s = 0.0F;
  packet.gy_deg_s = 0.0F;
  packet.gz_deg_s = 0.0F;
  packet.is_calibrated = 1;
  packet.rssi_dbm = kGloveRssiDbm;
  return packet;
}

serial::GloveStatusFwd PretendPlatform::glove_status() {
  serial::GloveStatusFwd packet{};
  packet.battery_pct = kGloveBatteryPct;
  packet.firmware_version = kGloveFirmwareVersion;
  return packet;
}

}  // namespace ondos::pretend
