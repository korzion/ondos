// SerialPort (ondos/serial_port.h). All members are called from the loop thread (or before run()), and a SerialPort
// must not outlive its EventLoop: the connection inside uses the loop's io_context.
#include "ondos/serial_port.h"

#include <asio/io_context.hpp>
#include <utility>

#include "open_stream.h"
#include "serial_connection.h"

namespace ondos {
namespace {

detail::SerialConnection::Stream open_stream(asio::io_context& io, const std::string& port_name, unsigned baud_rate) {
  if (detail::is_tcp_stream_name(port_name)) {
    return detail::open_tcp_stream(io, port_name);
  }
  return detail::open_serial_port(io, port_name, baud_rate);
}

}  // namespace

struct SerialPort::Impl {
  Impl(asio::io_context& io, const std::string& port_name, unsigned baud_rate)
      : connection(std::make_shared<detail::SerialConnection>(io, open_stream(io, port_name, baud_rate))) {}

  std::shared_ptr<detail::SerialConnection> connection;
};

SerialPort::SerialPort(EventLoop& loop, const std::string& port_name, unsigned baud_rate)
    : impl_(std::make_unique<Impl>(loop.io_context(), port_name, baud_rate)) {}

SerialPort::~SerialPort() { impl_->connection->close(); }

void SerialPort::start_reading(ReceiveHandler on_receive, ErrorHandler on_error) {
  impl_->connection->start_reading(std::move(on_receive), std::move(on_error));
}

void SerialPort::write(std::vector<std::uint8_t> bytes) { impl_->connection->write(std::move(bytes)); }

void SerialPort::close() { impl_->connection->close(); }

bool SerialPort::is_open() const { return impl_->connection->is_open(); }

}  // namespace ondos
