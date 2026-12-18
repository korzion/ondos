#include "serial_port_link.h"

#include <memory>
#include <utility>

namespace ondos::bridge {

SerialPortLink::SerialPortLink(EventLoop& loop, const std::string& port_name) : port_(loop, port_name, kBaudRate) {}

void SerialPortLink::start_reading(ReceiveHandler on_receive, ErrorHandler on_error) {
  port_.start_reading(std::move(on_receive), std::move(on_error));
}

void SerialPortLink::write(std::vector<std::uint8_t> bytes) { port_.write(std::move(bytes)); }

SerialLinkOpener make_serial_port_opener(EventLoop& loop) {
  return [&loop](const std::string& port_name) -> std::unique_ptr<SerialLink> {
    return std::make_unique<SerialPortLink>(loop, port_name);
  };
}

}  // namespace ondos::bridge
