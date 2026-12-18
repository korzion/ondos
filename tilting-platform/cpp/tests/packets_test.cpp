// Framing and the conversions between packets and messages. The literal frames were computed by shared/protocol
// (Python), so the C++ framing is checked against it and not against itself.
#include <gtest/gtest.h>

#include <cstdint>
#include <limits>

#include "fake_serial_link.h"
#include "frame_reader.h"
#include "packets.h"
#include "variables.h"

namespace ondos::bridge {
namespace {

std::vector<Bytes> read_frames(const Bytes& frames) {
  FrameReader reader;
  return reader.feed(frames.data(), frames.size());
}

TEST(Packets, HostStateFrameIsTheBytesOfPython) {
  const Bytes expected = {0x03, 0x1E, 0x02, 0x03, 0x9C, 0xF2, 0x00};
  EXPECT_EQ(frame_packet(host_state_packet(msg::State::kPlaying, msg::Mode::kGlove)), expected);
}

TEST(Packets, CommandFramesAreTheBytesOfPython) {
  EXPECT_EQ(frame_packet(command_packet(ondos::SerialCommand::EStop)), (Bytes{0x02, 0x22, 0x03, 0x8B, 0x7D, 0x00}));
  EXPECT_EQ(frame_packet(command_packet(ondos::SerialCommand::ClearEStop)),
            (Bytes{0x05, 0x22, 0x01, 0xAA, 0x6D, 0x00}));
}

TEST(Packets, TargetTiltFrameIsTheBytesOfPython) {
  const Bytes expected = {0x02, 0x1F, 0x01, 0x03, 0xC0, 0x3F, 0x01, 0x01, 0x04, 0xC0, 0xB3, 0xDD, 0x00};
  EXPECT_EQ(frame_packet(target_tilt_packet(1.5, -2.0)), expected);
}

TEST(Packets, WarningFrameIsTheBytesOfPython) {
  const Bytes expected = {0x06, 0x20, 0x01, 0x32, 0x7A, 0x6F, 0x00};
  EXPECT_EQ(frame_packet(warning_packet(msg::WarningKind::kAwayFromExit, 50.0)), expected);
}

TEST(Packets, SettingsFrameOfTheDefaultsIsTheBytesOfPython) {
  const Bytes expected = {0x02, 0x21, 0x01, 0x03, 0x40, 0x41, 0x01, 0x03, 0x70, 0x42, 0x01, 0x03, 0x80, 0x3F,
                          0x01, 0x05, 0xC0, 0x3F, 0x01, 0x64, 0x01, 0x05, 0x80, 0x3F, 0xEF, 0xE0, 0x00};
  EXPECT_EQ(frame_packet(Variables().settings()), expected);
}

TEST(Packets, PlatformStateFromPythonBecomesTheMessage) {
  const Bytes frame = {0x02, 0x14, 0x01, 0x03, 0xC0, 0x3F, 0x01, 0x01, 0x02, 0xC0, 0x01, 0x03, 0x80, 0x3F, 0x01, 0x06,
                       0x80, 0xBF, 0x02, 0x01, 0x03, 0x01, 0x01, 0x03, 0x01, 0x01, 0x01, 0x03, 0x2B, 0x07, 0x00};
  const auto payloads = read_frames(frame);
  ASSERT_EQ(payloads.size(), 1U);
  const auto packet = read_packet<serial::PlatformState>(payloads[0]);
  ASSERT_TRUE(packet.has_value());
  const auto state = platform_state_message(*packet);
  ASSERT_TRUE(state.has_value());
  EXPECT_DOUBLE_EQ(state->tilt_x_deg, 1.5);
  EXPECT_DOUBLE_EQ(state->tilt_y_deg, -2.0);
  EXPECT_DOUBLE_EQ(state->applied_tilt_x_deg, 1.0);
  EXPECT_DOUBLE_EQ(state->applied_tilt_y_deg, -1.0);
  EXPECT_EQ(state->source, msg::PlatformSource::kAi);
  EXPECT_EQ(state->mode, msg::Mode::kAi);
  EXPECT_EQ(state->mode_button_presses, 3);
  EXPECT_TRUE(state->is_e_stop);
  EXPECT_TRUE(state->is_laptop_connected);
  EXPECT_FALSE(state->is_glove_connected);
  EXPECT_EQ(state->fault, msg::Fault::kNone);
}

TEST(Packets, ABigFrameWithManyZeroBytesRoundTrips) {
  serial::Settings settings = Variables().settings();
  settings.max_tilt_deg = 0.0F;  // zero bytes in the payload need COBS codes
  settings.glove_gain = 0.0F;
  const auto payloads = read_frames(frame_packet(settings));
  ASSERT_EQ(payloads.size(), 1U);
  const auto read = read_packet<serial::Settings>(payloads[0]);
  ASSERT_TRUE(read.has_value());
  EXPECT_EQ(value_of(read->max_tilt_deg), 0.0F);
  EXPECT_EQ(value_of(read->glove_gain), 0.0F);
  EXPECT_EQ(value_of(read->filter_strength), 1.0F);
}

TEST(Packets, ReadPacketNeedsTheRightSizeAndType) {
  const Bytes host_state = {serial::MSG_HOST_STATE, 2, 0};
  EXPECT_TRUE(read_packet<serial::HostState>(host_state).has_value());
  EXPECT_FALSE(read_packet<serial::HostState>(Bytes{serial::MSG_HOST_STATE, 2}).has_value());
  EXPECT_FALSE(read_packet<serial::HostState>(Bytes{serial::MSG_HOST_STATE, 2, 0, 0}).has_value());
  EXPECT_FALSE(read_packet<serial::HostState>(Bytes{serial::MSG_WARNING, 2, 0}).has_value());
}

TEST(Packets, ACodeThatIsNotInTheTableGivesNoMessage) {
  serial::PlatformState packet{};
  EXPECT_TRUE(platform_state_message(packet).has_value());
  serial::PlatformState bad_source{};
  bad_source.source = 9;
  EXPECT_FALSE(platform_state_message(bad_source).has_value());
  serial::PlatformState bad_mode{};
  bad_mode.mode = 9;
  EXPECT_FALSE(platform_state_message(bad_mode).has_value());
  serial::PlatformState bad_fault{};
  bad_fault.fault = 9;
  EXPECT_FALSE(platform_state_message(bad_fault).has_value());
}

TEST(Packets, BoolsOnTheWireAreAnyValueThatIsNotZero) {
  serial::PlatformState packet{};
  packet.is_e_stop = 2;
  packet.is_laptop_connected = 255;
  const auto state = platform_state_message(packet);
  ASSERT_TRUE(state.has_value());
  EXPECT_TRUE(state->is_e_stop);
  EXPECT_TRUE(state->is_laptop_connected);
  EXPECT_FALSE(state->is_glove_connected);
}

TEST(Packets, GloveStateTakesTheBatteryAndFirmwareFromTheStatus) {
  serial::GloveDataFwd data{};
  data.hand_tilt_x_deg = 3.5F;
  data.az_m_s2 = 9.5F;
  data.is_calibrated = 1;
  data.rssi_dbm = -60;
  serial::GloveStatusFwd status{};
  status.battery_pct = 80;
  status.firmware_version = 7;
  const msg::GloveState state = glove_state_message(data, status);
  EXPECT_DOUBLE_EQ(state.hand_tilt_x_deg, 3.5);
  EXPECT_DOUBLE_EQ(state.az_m_s2, 9.5);
  EXPECT_TRUE(state.is_calibrated);
  EXPECT_EQ(state.rssi_dbm, -60);
  EXPECT_EQ(state.battery_pct, 80);
  EXPECT_EQ(state.firmware_version, 7);
  EXPECT_TRUE(state.is_connected);
}

TEST(Packets, WarningIntensityRoundsTiesToEvenLikePythonRound) {
  EXPECT_EQ(warning_packet(msg::WarningKind::kNotMoving, 0.5).intensity_pct, 0);
  EXPECT_EQ(warning_packet(msg::WarningKind::kNotMoving, 1.5).intensity_pct, 2);
  EXPECT_EQ(warning_packet(msg::WarningKind::kNotMoving, 2.5).intensity_pct, 2);
  EXPECT_EQ(warning_packet(msg::WarningKind::kNotMoving, 50.5).intensity_pct, 50);
  EXPECT_EQ(warning_packet(msg::WarningKind::kNotMoving, 51.5).intensity_pct, 52);
  EXPECT_EQ(warning_packet(msg::WarningKind::kNotMoving, 99.4).intensity_pct, 99);
}

TEST(Packets, EveryStateAndModeHasItsOwnCode) {
  EXPECT_EQ(wire_state(msg::State::kSetup), ondos::State::Setup);
  EXPECT_EQ(wire_state(msg::State::kReady), ondos::State::Ready);
  EXPECT_EQ(wire_state(msg::State::kPlaying), ondos::State::Playing);
  EXPECT_EQ(wire_state(msg::State::kPaused), ondos::State::Paused);
  EXPECT_EQ(wire_state(msg::State::kFinished), ondos::State::Finished);
  EXPECT_EQ(wire_state(msg::State::kEStop), ondos::State::EStop);
  EXPECT_EQ(wire_mode(msg::Mode::kGlove), ondos::Mode::Glove);
  EXPECT_EQ(wire_mode(msg::Mode::kAi), ondos::Mode::Ai);
  EXPECT_EQ(wire_mode(msg::Mode::kSimple), ondos::Mode::Simple);
  EXPECT_EQ(wire_warning_kind(msg::WarningKind::kNotMoving), ondos::WarningKind::NotMoving);
  EXPECT_EQ(wire_warning_kind(msg::WarningKind::kAwayFromExit), ondos::WarningKind::AwayFromExit);
}

TEST(Packets, CodesFromTheBoardBecomeTheMessageEnums) {
  EXPECT_EQ(mode_from_wire(1), msg::Mode::kAi);
  EXPECT_EQ(source_from_wire(3), msg::PlatformSource::kSimple);
  EXPECT_EQ(fault_from_wire(6), msg::Fault::kCalibration);
  EXPECT_FALSE(mode_from_wire(3).has_value());
  EXPECT_FALSE(source_from_wire(4).has_value());
  EXPECT_FALSE(fault_from_wire(7).has_value());
}

}  // namespace
}  // namespace ondos::bridge
