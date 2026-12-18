// The byte stream behind a SerialPort: reads, a write queue, a write timeout. Internal to shared/cpp.
//
// Every asynchronous operation holds a shared_ptr to the connection, so its buffers outlive close() and the
// SerialPort that owns it. Everything runs in the loop thread; there are no locks.
#pragma once

#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/serial_port.hpp>
#include <asio/steady_timer.hpp>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <system_error>
#include <variant>
#include <vector>

#include "ondos/serial_port.h"

namespace ondos::detail {

class SerialConnection : public std::enable_shared_from_this<SerialConnection> {
 public:
  using Stream = std::variant<asio::serial_port, asio::ip::tcp::socket>;
  using ReceiveHandler = SerialPort::ReceiveHandler;
  using ErrorHandler = SerialPort::ErrorHandler;

  static constexpr std::size_t kReadBufferSize = 4096;
  // Same as SERIAL_WRITE_TIMEOUT_S of the Python bridge: a stuck write must not hold up an e_stop.
  static constexpr std::chrono::milliseconds kWriteTimeout{100};

  SerialConnection(asio::io_context& io, Stream stream);
  SerialConnection(const SerialConnection&) = delete;
  SerialConnection& operator=(const SerialConnection&) = delete;
  SerialConnection(SerialConnection&&) = delete;
  SerialConnection& operator=(SerialConnection&&) = delete;

  // Replaces both handlers; the first call starts reading, later calls start no second read.
  void start_reading(ReceiveHandler on_receive, ErrorHandler on_error);
  void write(std::vector<std::uint8_t> bytes);
  // Drops the bytes not written yet. After it no handler is called again. Idempotent.
  void close();
  [[nodiscard]] bool is_open() const;

 private:
  void read_next();
  void on_read(const std::error_code& error, std::size_t size);
  void deliver(const std::vector<std::uint8_t>& received);

  void write_front();
  void on_write(const std::error_code& error);
  void arm_write_timeout();
  void disarm_write_timeout();
  void on_write_timeout(const std::error_code& error);

  // Closes the stream, then reports the error once: now, or when start_reading is called.
  void fail(const std::error_code& error);
  void shut_down();
  void post_early_error();
  void report_early_error();
  void report_error(const std::error_code& error);

  Stream stream_;
  // Our own flag, not asio::error::operation_aborted, decides whether a completed operation still counts: on
  // Windows, unplugging the USB cable completes the pending read with that same code, and it must be reported.
  bool is_open_ = true;
  bool has_started_reading_ = false;
  std::array<std::uint8_t, kReadBufferSize> read_buffer_{};
  ReceiveHandler on_receive_;
  ErrorHandler on_error_;
  std::optional<std::error_code> early_error_;  // a failure before start_reading was called
  // The front is being written; it stays in the queue until Asio has finished with its memory.
  std::deque<std::vector<std::uint8_t>> write_queue_;
  asio::steady_timer write_timer_;
};

}  // namespace ondos::detail
