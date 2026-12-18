// IF-02 serial packets: framing, and the conversions between the packet structs of ondos_packets.h and the bus
// messages. The other files of the bridge work with messages and these functions, never with bytes.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos_framing.h"
#include "ondos_packets.h"

namespace ondos::bridge {

using Bytes = std::vector<std::uint8_t>;

inline constexpr std::uint8_t kFrameDelimiter = 0x00;  // IF-02: every frame ends with 0x00

// The frame of a packet, ready to be written.
template <typename Packet>
Bytes frame_packet(const Packet& packet) {
  constexpr std::size_t kPayloadBytes = sizeof(Packet);
  std::array<std::uint8_t, kPayloadBytes> payload{};
  std::memcpy(payload.data(), &packet, kPayloadBytes);
  std::array<std::uint8_t, kPayloadBytes + 2> with_crc{};  // ondos_framing.h: payload and its CRC
  std::array<std::uint8_t, kPayloadBytes + kPayloadBytes / 254 + 5> framed{};  // ondos_framing.h: COBS and delimiter
  const std::size_t framed_bytes = ondos::frame(payload.data(), kPayloadBytes, with_crc.data(), framed.data());
  return Bytes(framed.begin(), framed.begin() + static_cast<std::ptrdiff_t>(framed_bytes));
}

// The packet in a payload; empty if the payload has another type or size.
template <typename Packet>
std::optional<Packet> read_packet(const Bytes& payload) {
  Packet packet{};
  if (payload.size() != sizeof(Packet) || payload.front() != packet.msg_type) {
    return std::nullopt;
  }
  std::memcpy(&packet, payload.data(), sizeof(Packet));
  return packet;
}

// ---- message -> packet code (throw std::invalid_argument for a value outside the enum)
ondos::State wire_state(msg::State state);
ondos::Mode wire_mode(msg::Mode mode);
ondos::WarningKind wire_warning_kind(msg::WarningKind kind);

// ---- packet code -> message (empty for a code that is not in the table)
std::optional<msg::Mode> mode_from_wire(std::uint8_t code);
std::optional<msg::PlatformSource> source_from_wire(std::uint8_t code);
std::optional<msg::Fault> fault_from_wire(std::uint8_t code);

// ---- packets the bridge writes
serial::HostState host_state_packet(msg::State state, msg::Mode mode);
serial::TargetTilt target_tilt_packet(double target_tilt_x_deg, double target_tilt_y_deg);
// intensity_pct is rounded to a whole number, ties to even (Python's round).
serial::Warning warning_packet(msg::WarningKind kind, double intensity_pct);
serial::Command command_packet(ondos::SerialCommand command);

// ---- packets the bridge reads
// Empty if a code of the packet is unknown.
std::optional<msg::PlatformState> platform_state_message(const serial::PlatformState& packet);
// The glove data with the battery and firmware version of the latest GloveStatusFwd.
msg::GloveState glove_state_message(const serial::GloveDataFwd& data, const serial::GloveStatusFwd& status);

}  // namespace ondos::bridge
