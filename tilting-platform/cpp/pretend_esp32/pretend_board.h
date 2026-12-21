// Single-threaded Asio TCP endpoint for pretend_esp32: serves one bridge connection at a time on 127.0.0.1.
// Reads IF-02 frames into PretendPlatform and sends PlatformState (plus GloveDataFwd/GloveStatusFwd with --glove)
// at rate_hz, with optional periodic quiet gaps (--gap-every-s / --gap-ms).
#pragma once

#include <array>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/steady_timer.hpp>
#include <chrono>
#include <cstdint>
#include <deque>
#include <optional>

#include "frame_reader.h"
#include "packets.h"
#include "pretend_options.h"
#include "pretend_platform.h"

namespace ondos::pretend {

class PretendBoard {
 public:
  // Binds and listens on 127.0.0.1:options.port (port 0 picks an ephemeral port for tests).
  PretendBoard(asio::io_context& io, const PretendOptions& options);
  ~PretendBoard();

  PretendBoard(const PretendBoard&) = delete;
  PretendBoard& operator=(const PretendBoard&) = delete;
  PretendBoard(PretendBoard&&) = delete;
  PretendBoard& operator=(PretendBoard&&) = delete;

  void start();
  void stop();

  [[nodiscard]] std::uint16_t local_port() const;
  [[nodiscard]] bool has_connection() const { return has_connection_; }
  [[nodiscard]] const PretendPlatform& platform() const { return platform_; }

 private:
  using Clock = std::chrono::steady_clock;

  void start_accept();
  void begin_session();
  void end_session();
  void start_read(std::uint64_t session_id);
  void schedule_tick(std::uint64_t session_id);
  void on_tick(std::uint64_t session_id);
  void enqueue_write(bridge::Bytes bytes, std::uint64_t session_id);
  void do_write(std::uint64_t session_id);
  [[nodiscard]] double elapsed_s(Clock::time_point now) const;

  PretendPlatform platform_;
  Clock::duration period_;
  Clock::duration gap_every_;
  Clock::duration gap_duration_;
  Clock::time_point start_time_;

  asio::ip::tcp::acceptor acceptor_;
  asio::ip::tcp::socket socket_;
  asio::steady_timer send_timer_;

  std::array<std::uint8_t, 4096> read_buffer_{};
  bridge::FrameReader frame_reader_;
  std::deque<bridge::Bytes> write_queue_;

  Clock::time_point next_tick_{};
  Clock::time_point next_status_{};
  std::optional<Clock::time_point> next_gap_;
  std::uint16_t seq_ = 0;

  bool is_stopped_ = false;
  bool has_connection_ = false;
  bool is_writing_ = false;
  std::uint64_t session_id_ = 0;
};

}  // namespace ondos::pretend
