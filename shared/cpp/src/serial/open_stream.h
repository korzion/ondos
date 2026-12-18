// Opening and closing the two kinds of byte stream behind a SerialPort: a real serial port, and a TCP connection
// ("socket://host:port", for tests only, like the URL handler of pyserial). Internal to shared/cpp.
#pragma once

#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/serial_port.hpp>
#include <string>
#include <string_view>

namespace ondos::detail {

inline constexpr std::string_view kTcpPrefix = "socket://";

[[nodiscard]] bool is_tcp_stream_name(const std::string& port_name);

// Opens the port with DTR and RTS off from the start, then baud rate and 8N1, no flow control.
// Throws std::system_error; its message contains port_name.
[[nodiscard]] asio::serial_port open_serial_port(asio::io_context& io, const std::string& port_name,
                                                 unsigned baud_rate);

// port_name is the whole name, "socket://host:port" (IPv6 addresses are not supported).
// Throws std::system_error (invalid_argument for a malformed name); its message contains port_name.
[[nodiscard]] asio::ip::tcp::socket open_tcp_stream(asio::io_context& io, const std::string& port_name);

// Close without throwing. Operations still pending complete with an error.
void close_stream(asio::serial_port& port) noexcept;
void close_stream(asio::ip::tcp::socket& socket) noexcept;

}  // namespace ondos::detail
