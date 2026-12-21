// Integration tests for PretendBoard's TCP endpoint (IF-02 framing over loopback, reconnect, --glove packets).
#include <gtest/gtest.h>

#include <array>
#include <asio/buffer.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/write.hpp>
#include <chrono>
#include <cstdint>
#include <optional>
#include <system_error>
#include <thread>
#include <vector>

#include "frame_reader.h"
#include "ondos_packets.h"
#include "packets.h"
#include "pretend_board.h"

namespace ondos::pretend {
namespace {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

// Copy packed packet fields by value before passing to EXPECT_* (which binds const T&).
template <typename T>
T val(T value) {
  return value;
}

template <typename Condition>
bool run_until(asio::io_context& io, Condition is_done, steady_clock::duration limit = std::chrono::seconds(3)) {
  const auto deadline = steady_clock::now() + limit;
  while (!is_done()) {
    if (steady_clock::now() >= deadline) {
      return false;
    }
    io.restart();
    if (io.run_one_for(milliseconds(5)) == 0) {
      std::this_thread::yield();
    }
  }
  return true;
}

class LoopbackClient {
 public:
  LoopbackClient(asio::io_context& io, std::uint16_t port) : socket_(io) {
    socket_.connect(asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), port));
    start_read();
  }

  template <typename Packet>
  void send_packet(const Packet& packet) {
    const bridge::Bytes framed = bridge::frame_packet(packet);
    asio::write(socket_, asio::buffer(framed));
  }

  void close() {
    is_closed_ = true;
    std::error_code ignored;
    socket_.close(ignored);
  }

  std::vector<serial::PlatformState> platform_states;
  std::vector<serial::GloveDataFwd> glove_data;
  std::vector<serial::GloveStatusFwd> glove_status;

 private:
  void start_read() {
    socket_.async_read_some(asio::buffer(buf_), [this](const std::error_code& error, std::size_t n) {
      if (is_closed_ || error) {
        return;
      }
      for (const bridge::Bytes& payload : reader_.feed(buf_.data(), n)) {
        if (const auto state = bridge::read_packet<serial::PlatformState>(payload)) {
          platform_states.push_back(*state);
        } else if (const auto gdata = bridge::read_packet<serial::GloveDataFwd>(payload)) {
          glove_data.push_back(*gdata);
        } else if (const auto gstatus = bridge::read_packet<serial::GloveStatusFwd>(payload)) {
          glove_status.push_back(*gstatus);
        }
      }
      start_read();
    });
  }

  asio::ip::tcp::socket socket_;
  std::array<std::uint8_t, 4096> buf_{};
  bridge::FrameReader reader_;
  bool is_closed_ = false;
};

TEST(PretendBoard, ServesFramedPacketsAndFollowsBridgeCommandsOverTcp) {
  asio::io_context io;
  PretendOptions options;
  options.port = 0;  // ephemeral port
  options.rate_hz = 100.0;
  options.is_glove_connected = true;

  PretendBoard board(io, options);
  board.start();

  LoopbackClient client(io, board.local_port());

  // Wait for initial PlatformState, GloveDataFwd and GloveStatusFwd.
  ASSERT_TRUE(run_until(io, [&] {
    return !client.platform_states.empty() && !client.glove_data.empty() && !client.glove_status.empty();
  }));
  EXPECT_EQ(val(client.glove_status.front().battery_pct), kGloveBatteryPct);
  EXPECT_EQ(val(client.glove_status.front().firmware_version), kGloveFirmwareVersion);

  // Send HostState(Playing, Ai) and TargetTilt(5.0, -3.0), verify PlatformState reports source=Ai and tilts.
  serial::HostState host{};
  host.state = static_cast<std::uint8_t>(ondos::State::Playing);
  host.mode = static_cast<std::uint8_t>(ondos::Mode::Ai);
  client.send_packet(host);

  serial::TargetTilt target{};
  target.target_tilt_x_deg = 5.0F;
  target.target_tilt_y_deg = -3.0F;
  client.send_packet(target);

  ASSERT_TRUE(run_until(io, [&] {
    return !client.platform_states.empty() &&
           client.platform_states.back().source == static_cast<std::uint8_t>(ondos::PlatformSource::Ai) &&
           client.platform_states.back().applied_tilt_x_deg > 0.1F;
  }));

  // Send e_stop and verify immediate level.
  serial::Command estop{};
  estop.cmd = static_cast<std::uint8_t>(ondos::SerialCommand::EStop);
  client.send_packet(estop);

  ASSERT_TRUE(run_until(io, [&] {
    return !client.platform_states.empty() && client.platform_states.back().is_e_stop == 1U &&
           client.platform_states.back().applied_tilt_x_deg == 0.0F;
  }));

  client.close();
  board.stop();
  io.restart();
  io.run();
}

TEST(PretendBoard, AcceptsNextBridgeAfterDisconnect) {
  asio::io_context io;
  PretendOptions options;
  options.port = 0;
  options.rate_hz = 100.0;
  options.is_glove_connected = false;

  PretendBoard board(io, options);
  board.start();

  LoopbackClient first(io, board.local_port());
  ASSERT_TRUE(run_until(io, [&] { return !first.platform_states.empty(); }));
  EXPECT_TRUE(first.glove_data.empty());  // --glove is off
  first.close();
  ASSERT_TRUE(run_until(io, [&] { return !board.has_connection(); }));

  LoopbackClient second(io, board.local_port());
  ASSERT_TRUE(run_until(io, [&] { return !second.platform_states.empty(); }));
  second.close();
  board.stop();
  io.restart();
  io.run();
}

TEST(PretendBoard, RefusesSecondInstanceOnSamePort) {
  asio::io_context io;
  PretendOptions first_options;
  first_options.port = 0;
  PretendBoard first(io, first_options);

  PretendOptions second_options;
  second_options.port = first.local_port();
  EXPECT_THROW(PretendBoard(io, second_options), std::system_error);

  first.stop();
}

}  // namespace
}  // namespace ondos::pretend
