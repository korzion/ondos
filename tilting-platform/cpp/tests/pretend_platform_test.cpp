// Unit tests for PretendPlatform state machine and IF-02 packet handling (pretend_platform.h / .cpp).
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <limits>
#include <sstream>
#include <string>
#include <vector>

#include "ondos_packets.h"
#include "pretend_platform.h"

namespace ondos::pretend {
namespace {

// Copy packed packet fields by value before passing to EXPECT_* (which binds const T&).
template <typename T>
T val(T value) {
  return value;
}

template <typename Packet>
std::vector<std::uint8_t> to_payload(const Packet& packet) {
  std::vector<std::uint8_t> bytes(sizeof(Packet));
  std::memcpy(bytes.data(), &packet, sizeof(Packet));
  return bytes;
}

std::vector<std::uint8_t> host_state_payload(ondos::State state, ondos::Mode mode) {
  serial::HostState packet{};
  packet.state = static_cast<std::uint8_t>(state);
  packet.mode = static_cast<std::uint8_t>(mode);
  return to_payload(packet);
}

std::vector<std::uint8_t> target_tilt_payload(float x_deg, float y_deg) {
  serial::TargetTilt packet{};
  packet.target_tilt_x_deg = x_deg;
  packet.target_tilt_y_deg = y_deg;
  return to_payload(packet);
}

std::vector<std::uint8_t> command_payload(ondos::SerialCommand cmd) {
  serial::Command packet{};
  packet.cmd = static_cast<std::uint8_t>(cmd);
  return to_payload(packet);
}

serial::Settings make_settings(float max_tilt, float max_speed, float gain = 1.0F, float deadzone = 1.5F) {
  serial::Settings packet{};
  packet.max_tilt_deg = max_tilt;
  packet.max_tilt_speed_deg_s = max_speed;
  packet.glove_gain = gain;
  packet.glove_deadzone_deg = deadzone;
  packet.is_vibration_enabled = 1;
  packet.vibration_intensity_pct = 100;
  packet.filter_strength = 1.0F;
  return packet;
}

TEST(PretendPlatform, StartsLevelAndDisconnectedWithFirmwareDefaults) {
  PretendPlatform platform;
  platform.step(0.0);
  const serial::PlatformState state = platform.platform_state(0.0);

  EXPECT_FLOAT_EQ(val(state.tilt_x_deg), 0.0F);
  EXPECT_FLOAT_EQ(val(state.tilt_y_deg), 0.0F);
  EXPECT_FLOAT_EQ(val(state.applied_tilt_x_deg), 0.0F);
  EXPECT_FLOAT_EQ(val(state.applied_tilt_y_deg), 0.0F);
  EXPECT_EQ(val(state.source), static_cast<std::uint8_t>(ondos::PlatformSource::None));
  EXPECT_EQ(val(state.mode), static_cast<std::uint8_t>(ondos::Mode::Glove));
  EXPECT_EQ(val(state.mode_button_presses), 0U);
  EXPECT_EQ(val(state.is_e_stop), 0U);
  EXPECT_EQ(val(state.is_laptop_connected), 0U);
  EXPECT_EQ(val(state.is_glove_connected), 0U);
  EXPECT_EQ(val(state.fault), static_cast<std::uint8_t>(ondos::Fault::None));
}

TEST(PretendPlatform, FollowsTargetInAiModeWithSlewAndClamp) {
  PretendPlatform platform;
  platform.step(0.0);
  platform.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Ai), 0.0);
  platform.on_payload(target_tilt_payload(20.0F, -15.0F), 0.0);

  platform.step(0.10);  // 60 deg/s * 0.10 s = 6 deg
  EXPECT_EQ(platform.source(), ondos::PlatformSource::Ai);
  EXPECT_NEAR(platform.applied().x_deg, 6.0, 1e-9);
  EXPECT_NEAR(platform.applied().y_deg, -6.0, 1e-9);

  platform.on_payload(target_tilt_payload(20.0F, -15.0F), 0.15);
  platform.step(0.25);  // another 9 deg -> clamped at max_tilt_deg (12.0)
  EXPECT_NEAR(platform.applied().x_deg, 12.0, 1e-9);
  EXPECT_NEAR(platform.applied().y_deg, -12.0, 1e-9);
}

TEST(PretendPlatform, CommandTimeoutAndHostStateTimeoutReturnToNone) {
  PretendPlatform platform;
  platform.step(0.0);
  platform.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Simple), 0.0);
  platform.on_payload(target_tilt_payload(8.0F, 0.0F), 0.0);
  platform.step(0.10);
  EXPECT_EQ(platform.source(), ondos::PlatformSource::Simple);
  EXPECT_NEAR(platform.applied().x_deg, 6.0, 1e-9);

  // At 0.20 s (>= COMMAND_TIMEOUT_S): source drops to none, laptop still connected (< 0.30 s).
  platform.step(0.20);
  EXPECT_EQ(platform.source(), ondos::PlatformSource::None);
  EXPECT_TRUE(platform.is_laptop_connected(0.20));
  EXPECT_NEAR(platform.applied().x_deg, 0.0, 1e-9);

  // At 0.30 s (>= HOST_STATE_TIMEOUT_S): laptop disconnected and mode falls back to glove.
  EXPECT_FALSE(platform.is_laptop_connected(0.30));
  EXPECT_EQ(val(platform.platform_state(0.30).mode), static_cast<std::uint8_t>(ondos::Mode::Glove));
}

TEST(PretendPlatform, EStopLevelsImmediatelyAndClearsStoredTarget) {
  PretendPlatform platform;
  platform.step(0.0);
  platform.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Ai), 0.0);
  platform.on_payload(target_tilt_payload(12.0F, -12.0F), 0.0);
  platform.step(0.15);
  EXPECT_NEAR(platform.applied().x_deg, 9.0, 1e-9);

  platform.on_payload(command_payload(ondos::SerialCommand::EStop), 0.16);
  platform.step(0.161);  // dt=1 ms: levels immediately, ignoring slew limit
  EXPECT_TRUE(platform.is_e_stop());
  EXPECT_EQ(platform.source(), ondos::PlatformSource::None);
  EXPECT_DOUBLE_EQ(platform.applied().x_deg, 0.0);
  EXPECT_DOUBLE_EQ(platform.applied().y_deg, 0.0);

  // Clearing e_stop does not resume the pre-e-stop target.
  platform.on_payload(command_payload(ondos::SerialCommand::ClearEStop), 0.17);
  platform.step(0.18);
  EXPECT_FALSE(platform.is_e_stop());
  EXPECT_EQ(platform.source(), ondos::PlatformSource::None);
}

TEST(PretendPlatform, NonFiniteTargetIsRejectedWithoutRefreshingTimeout) {
  const float nan_f = std::numeric_limits<float>::quiet_NaN();
  const float inf_f = std::numeric_limits<float>::infinity();

  PretendPlatform platform;
  platform.step(0.0);
  platform.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Ai), 0.0);
  platform.on_payload(target_tilt_payload(6.0F, 0.0F), 0.0);
  platform.step(0.10);
  EXPECT_EQ(platform.source(), ondos::PlatformSource::Ai);

  platform.on_payload(target_tilt_payload(nan_f, 1.0F), 0.15);
  platform.on_payload(target_tilt_payload(1.0F, inf_f), 0.16);
  EXPECT_EQ(platform.rejected_targets(), 2U);

  platform.step(0.21);  // original target at 0.0 timed out
  EXPECT_EQ(platform.source(), ondos::PlatformSource::None);
}

TEST(PretendPlatform, SettingsRespectHardwareLimitsAndIgnoreInvalidValues) {
  PretendPlatform platform;
  platform.on_payload(to_payload(make_settings(25.0F, 5.0F, 2.5F, 0.5F)), 0.0);
  EXPECT_DOUBLE_EQ(platform.max_tilt_deg(), kHwMaxTiltDeg);
  EXPECT_DOUBLE_EQ(platform.max_tilt_speed_deg_s(), kMinTiltSpeedDegS);
  EXPECT_DOUBLE_EQ(platform.glove_gain(), 2.5);
  EXPECT_DOUBLE_EQ(platform.glove_deadzone_deg(), 0.5);

  platform.on_payload(to_payload(make_settings(8.0F, 500.0F, 0.0F, 0.0F)), 0.1);
  EXPECT_DOUBLE_EQ(platform.max_tilt_deg(), 8.0);
  EXPECT_DOUBLE_EQ(platform.max_tilt_speed_deg_s(), kHwMaxTiltSpeedDegS);
  EXPECT_DOUBLE_EQ(platform.glove_gain(), 0.0);
  EXPECT_DOUBLE_EQ(platform.glove_deadzone_deg(), 0.0);

  const float nan_f = std::numeric_limits<float>::quiet_NaN();
  platform.on_payload(to_payload(make_settings(-1.0F, 0.0F, -2.0F, -3.0F)), 0.2);
  platform.on_payload(to_payload(make_settings(nan_f, nan_f, nan_f, nan_f)), 0.3);
  EXPECT_DOUBLE_EQ(platform.max_tilt_deg(), 8.0);
  EXPECT_DOUBLE_EQ(platform.max_tilt_speed_deg_s(), kHwMaxTiltSpeedDegS);
  EXPECT_DOUBLE_EQ(platform.glove_gain(), 0.0);
  EXPECT_DOUBLE_EQ(platform.glove_deadzone_deg(), 0.0);
}

TEST(PretendPlatform, GloveModeDeadzoneGainAndPackets) {
  PretendPlatform disconnected(false);
  disconnected.step(0.0);
  disconnected.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Glove), 0.0);
  disconnected.step(0.05);
  EXPECT_EQ(disconnected.source(), ondos::PlatformSource::None);

  PretendPlatform connected(true);
  EXPECT_DOUBLE_EQ(connected.deadzone_and_gain(1.5), 0.0);
  EXPECT_DOUBLE_EQ(connected.deadzone_and_gain(-1.5), 0.0);
  EXPECT_DOUBLE_EQ(connected.deadzone_and_gain(6.0), 4.5);
  EXPECT_DOUBLE_EQ(connected.deadzone_and_gain(-6.0), -4.5);

  connected.step(0.0);
  connected.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Glove), 0.0);
  connected.step(0.10);  // at t=0.10 s, hand_tilt is near (6, 0.94)
  EXPECT_EQ(connected.source(), ondos::PlatformSource::Glove);
  EXPECT_GT(connected.applied().x_deg, 0.0);

  const serial::GloveDataFwd data = connected.glove_data(42, 0.0);
  EXPECT_EQ(val(data.seq), 42U);
  EXPECT_FLOAT_EQ(val(data.hand_tilt_x_deg), static_cast<float>(kHandCircleDeg));
  EXPECT_NEAR(val(data.hand_tilt_y_deg), 0.0F, 1e-5F);
  EXPECT_FLOAT_EQ(val(data.az_m_s2), kGravityAzMs2);
  EXPECT_EQ(val(data.is_calibrated), 1U);
  EXPECT_EQ(val(data.rssi_dbm), kGloveRssiDbm);

  const serial::GloveStatusFwd status = PretendPlatform::glove_status();
  EXPECT_EQ(val(status.battery_pct), kGloveBatteryPct);
  EXPECT_EQ(val(status.firmware_version), kGloveFirmwareVersion);
}

TEST(PretendPlatform, LargeDtClampedAndInvalidPayloadsDropped) {
  PretendPlatform platform;
  platform.on_payload({}, 0.0);
  platform.on_payload({0xFF, 0x01, 0x02}, 0.0);       // unknown msg_type
  platform.on_payload({serial::MSG_HOST_STATE, 0x02}, 0.0);  // truncated
  platform.on_payload({serial::MSG_HOST_STATE, 0x99, 0x00}, 0.0);  // invalid state enum
  platform.on_payload({serial::MSG_HOST_STATE, 0x02, 0x99}, 0.0);  // invalid mode enum
  platform.on_payload({serial::MSG_COMMAND, 0x99}, 0.0);           // invalid command enum
  platform.on_payload({serial::MSG_WARNING, 0x99, 50}, 0.0);       // invalid warning kind
  EXPECT_TRUE(platform.received().empty());

  platform.step(0.0);
  platform.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Ai), 1.0);
  platform.on_payload(target_tilt_payload(10.0F, 0.0F), 1.0);
  platform.step(1.05);  // dt = 1.05 > kMaxDtS (0.200) -> uses kDefaultDtS (0.020) -> 60 * 0.02 = 1.2 deg
  EXPECT_NEAR(platform.applied().x_deg, 1.2, 1e-9);
}

TEST(PretendPlatform, LogsImportantEventsAndDroppedPacketsWithoutVerbose) {
  struct ClogCapture {
    std::ostringstream stream;
    std::streambuf* previous = std::clog.rdbuf(stream.rdbuf());
    ~ClogCapture() { std::clog.rdbuf(previous); }
  } capture;

  PretendPlatform platform(false, false);  // verbose off
  platform.step(0.0);
  platform.on_payload(to_payload(make_settings(10.0F, 50.0F)), 0.0);
  platform.on_payload(host_state_payload(ondos::State::Playing, ondos::Mode::Ai), 0.0);
  platform.on_payload(target_tilt_payload(4.0F, 0.0F), 0.0);
  platform.step(0.05);
  platform.on_payload(command_payload(ondos::SerialCommand::EStop), 0.06);

  serial::Warning warning{};
  warning.kind = static_cast<std::uint8_t>(ondos::WarningKind::NotMoving);
  warning.intensity_pct = 75;
  platform.on_payload(to_payload(warning), 0.07);

  platform.on_payload({}, 0.08);
  platform.on_payload({0xFF, 0x01}, 0.08);
  platform.on_payload({serial::MSG_HOST_STATE, 0x02}, 0.08);
  platform.on_payload({serial::MSG_COMMAND, 0x99}, 0.08);

  const std::string log = capture.stream.str();
  EXPECT_NE(log.find("settings max_tilt_deg=10.0 max_tilt_speed_deg_s=50"), std::string::npos) << log;
  EXPECT_NE(log.find("source none -> ai"), std::string::npos) << log;
  EXPECT_NE(log.find("command e_stop"), std::string::npos) << log;
  EXPECT_NE(log.find("warning not_moving 75%"), std::string::npos) << log;
  EXPECT_NE(log.find("dropped a packet: empty payload"), std::string::npos) << log;
  EXPECT_NE(log.find("dropped a packet: unknown message type 0xFF"), std::string::npos) << log;
  EXPECT_NE(log.find("dropped a packet: bad size 2 for HostState"), std::string::npos) << log;
  EXPECT_NE(log.find("dropped a packet: unknown Command code=153"), std::string::npos) << log;
}

}  // namespace
}  // namespace ondos::pretend
