// Serial port helper on Asio (PORTING.md sections 5 and 6), used by the A bridge and the B bench tools.
// Body: Mohammed. Framing (COBS + CRC) stays in shared/firmware/include/ondos_framing.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

#include "ondos/event_loop.h"

namespace ondos {

// Every member is called from the loop thread (or before run()), and a SerialPort must not outlive its EventLoop.
//
// Failures (a read or write error, the cable unplugged): the port is already closed when on_error runs, and on_error
// runs once. To reconnect, make a new SerialPort; a handler may destroy the port it belongs to.
class SerialPort {
 public:
  using ReceiveHandler = std::function<void(const std::uint8_t* data, std::size_t size)>;
  using ErrorHandler = std::function<void(const std::error_code& error)>;

  // Opens the port on the loop's io_context with DTR and RTS off (otherwise the glove resets).
  // Throws std::system_error if the port cannot be opened.
  // "socket://host:port" opens a TCP connection instead, for tests only: the constructor blocks until it is connected.
  SerialPort(EventLoop& loop, const std::string& port_name, unsigned baud_rate);
  ~SerialPort();
  SerialPort(const SerialPort&) = delete;
  SerialPort& operator=(const SerialPort&) = delete;
  SerialPort(SerialPort&&) = delete;
  SerialPort& operator=(SerialPort&&) = delete;

  // Handlers run in the loop thread. Reading starts with the first call of start_reading.
  void start_reading(ReceiveHandler on_receive, ErrorHandler on_error);

  // Queued and written without blocking the loop. Ignored when the port is closed.
  // A write that is not finished 100 ms after it starts fails with asio::error::timed_out. The limit is per call: at
  // 921600 baud, more than about 9 KB in one call does not fit.
  void write(std::vector<std::uint8_t> bytes);

  // Drops the bytes not written yet. No handler runs after it.
  void close();
  [[nodiscard]] bool is_open() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ondos
