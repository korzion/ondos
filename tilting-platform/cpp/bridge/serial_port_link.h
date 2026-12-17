// The real SerialLink: a thin wrapper of ondos::SerialPort.
#pragma once

#include <string>

#include "ondos/event_loop.h"
#include "ondos/serial_port.h"
#include "serial_link.h"

namespace ondos::bridge {

inline constexpr unsigned kBaudRate = 921600;  // IF-02: 921600 baud, 8N1

class SerialPortLink final : public SerialLink {
 public:
  SerialPortLink(EventLoop& loop, const std::string& port_name);

  void start_reading(ReceiveHandler on_receive, ErrorHandler on_error) override;
  void write(std::vector<std::uint8_t> bytes) override;

 private:
  SerialPort port_;
};

SerialLinkOpener make_serial_port_opener(EventLoop& loop);

}  // namespace ondos::bridge
