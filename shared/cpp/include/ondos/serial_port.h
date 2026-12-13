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

class SerialPort {
 public:
  using ReceiveHandler = std::function<void(const std::uint8_t* data, std::size_t size)>;
  using ErrorHandler = std::function<void(const std::error_code& error)>;

  // Opens the port on the loop's io_context with DTR and RTS off (otherwise the glove resets).
  // Throws std::system_error if the port cannot be opened.
  SerialPort(EventLoop& loop, const std::string& port_name, unsigned baud_rate);
  ~SerialPort();
  SerialPort(const SerialPort&) = delete;
  SerialPort& operator=(const SerialPort&) = delete;
  SerialPort(SerialPort&&) = delete;
  SerialPort& operator=(SerialPort&&) = delete;

  // Handlers run in the loop thread. Reading starts with the first call of start_reading.
  void start_reading(ReceiveHandler on_receive, ErrorHandler on_error);

  // Queued and written without blocking the loop.
  void write(std::vector<std::uint8_t> bytes);

  void close();
  [[nodiscard]] bool is_open() const;

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ondos
