// The serial port as BoardLink uses it. The real one wraps ondos::SerialPort (serial_port_link.h); the tests use a
// fake, so no port is needed.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <vector>

namespace ondos::bridge {

// Same rules as ondos::SerialPort: every member is called from the loop thread, write() only queues the bytes,
// on_error runs once after the link is closed, and a handler may destroy the link it belongs to.
class SerialLink {
 public:
  using ReceiveHandler = std::function<void(const std::uint8_t* data, std::size_t size)>;
  using ErrorHandler = std::function<void(const std::error_code& error)>;

  SerialLink() = default;
  virtual ~SerialLink() = default;
  SerialLink(const SerialLink&) = delete;
  SerialLink& operator=(const SerialLink&) = delete;

  virtual void start_reading(ReceiveHandler on_receive, ErrorHandler on_error) = 0;
  virtual void write(std::vector<std::uint8_t> bytes) = 0;
};

// Opens the named port; throws std::system_error if it cannot be opened.
using SerialLinkOpener = std::function<std::unique_ptr<SerialLink>(const std::string& port_name)>;

}  // namespace ondos::bridge
