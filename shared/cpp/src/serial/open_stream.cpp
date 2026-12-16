#include "open_stream.h"

#include <algorithm>
#include <asio/connect.hpp>
#include <cerrno>
#include <system_error>

#ifdef _WIN32
#include <windows.h>
#else
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>
#endif

namespace ondos::detail {
namespace {

constexpr unsigned kDataBits = 8;

void throw_if_failed(const std::error_code& error, std::string_view action, const std::string& port_name) {
  if (error) {
    throw std::system_error(error, std::string(action) + " " + port_name);
  }
}

// What differs between Windows and Linux when a serial port is opened and closed.
#ifdef _WIN32

std::error_code last_error() { return std::error_code(static_cast<int>(::GetLastError()), std::system_category()); }

// Asio's open() already opens the port with both lines off, so there is no pulse. They are switched off here again
// with one GetCommState/SetCommState, so that we do not depend on an Asio internal.
std::error_code switch_modem_lines_off(asio::serial_port& port) {
  const HANDLE handle = port.native_handle();
  DCB state{};
  state.DCBlength = sizeof(state);
  if (!::GetCommState(handle, &state)) {
    return last_error();
  }
  state.fDtrControl = DTR_CONTROL_DISABLE;
  state.fRtsControl = RTS_CONTROL_DISABLE;
  return ::SetCommState(handle, &state) ? std::error_code() : last_error();
}

// asio::serial_port_base::flow_control is NOT set here: its store() sets fDtrControl and fRtsControl to ENABLE,
// which resets the glove. Asio's open() leaves flow control off anyway.
std::error_code set_flow_control_off(asio::serial_port&) { return {}; }

// Nothing to do: closing the handle does not wait for unsent bytes.
void discard_unsent_bytes(asio::serial_port&) {}

#else

// One ioctl for both lines. Clearing them one by one passes through RTS on / DTR off, which is the reset signal of
// the ESP32. The kernel raises both inside open() itself; that cannot be avoided. A pseudo terminal has no such
// lines (EINVAL, ENOTTY); pyserial ignores the same two errors.
std::error_code switch_modem_lines_off(asio::serial_port& port) {
  int lines = TIOCM_DTR | TIOCM_RTS;
  if (::ioctl(port.native_handle(), TIOCMBIC, &lines) == 0) {
    return {};
  }
  const int error_number = errno;
  if (error_number == EINVAL || error_number == ENOTTY) {
    return {};
  }
  return std::error_code(error_number, std::system_category());
}

// Linux: correct and safe here, and needed because a previous program may have left CRTSCTS on.
std::error_code set_flow_control_off(asio::serial_port& port) {
  std::error_code error;
  port.set_option(asio::serial_port_base::flow_control(asio::serial_port_base::flow_control::none), error);
  return error;
}

// The kernel's close() waits up to 30 s for unsent bytes (a dead device never takes them), which would freeze the
// loop.
void discard_unsent_bytes(asio::serial_port& port) {
  if (port.is_open()) {
    static_cast<void>(::tcflush(port.native_handle(), TCOFLUSH));
  }
}

#endif

std::error_code set_line_options(asio::serial_port& port, unsigned baud_rate) {
  std::error_code error;
  port.set_option(asio::serial_port_base::baud_rate(baud_rate), error);
  if (!error) {
    port.set_option(asio::serial_port_base::character_size(kDataBits), error);
  }
  if (!error) {
    port.set_option(asio::serial_port_base::parity(asio::serial_port_base::parity::none), error);
  }
  if (!error) {
    port.set_option(asio::serial_port_base::stop_bits(asio::serial_port_base::stop_bits::one), error);
  }
  return error ? error : set_flow_control_off(port);
}

struct HostAndPort {
  std::string host;
  std::string port;
};

[[noreturn]] void throw_malformed_endpoint(const std::string& port_name) {
  throw std::system_error(std::make_error_code(std::errc::invalid_argument),
                          "malformed endpoint " + port_name + ", expected socket://host:port");
}

bool is_number(std::string_view text) {
  return !text.empty() && std::all_of(text.begin(), text.end(), [](char c) { return c >= '0' && c <= '9'; });
}

HostAndPort split_endpoint(const std::string& port_name) {
  const std::string_view endpoint = std::string_view(port_name).substr(kTcpPrefix.size());
  const std::size_t colon = endpoint.rfind(':');
  if (colon == std::string_view::npos) {
    throw_malformed_endpoint(port_name);
  }
  const std::string_view host = endpoint.substr(0, colon);
  const std::string_view port = endpoint.substr(colon + 1);
  if (host.empty() || !is_number(port)) {
    throw_malformed_endpoint(port_name);
  }
  return {std::string(host), std::string(port)};
}

}  // namespace

bool is_tcp_stream_name(const std::string& port_name) {
  return std::string_view(port_name).substr(0, kTcpPrefix.size()) == kTcpPrefix;
}

asio::serial_port open_serial_port(asio::io_context& io, const std::string& port_name, unsigned baud_rate) {
  asio::serial_port port(io);  // closes itself if one of the steps below throws
  std::error_code error;
  port.open(port_name, error);
  throw_if_failed(error, "cannot open serial port", port_name);
  throw_if_failed(switch_modem_lines_off(port), "cannot switch DTR and RTS off on", port_name);
  throw_if_failed(set_line_options(port, baud_rate), "cannot configure serial port", port_name);
  return port;
}

asio::ip::tcp::socket open_tcp_stream(asio::io_context& io, const std::string& port_name) {
  const HostAndPort address = split_endpoint(port_name);
  std::error_code error;
  asio::ip::tcp::resolver resolver(io);
  const auto endpoints =
      resolver.resolve(address.host, address.port, asio::ip::resolver_base::numeric_service, error);
  throw_if_failed(error, "cannot resolve", port_name);

  asio::ip::tcp::socket socket(io);
  asio::connect(socket, endpoints, error);
  throw_if_failed(error, "cannot connect to", port_name);
  // Small frames must not be held back (pyserial does the same).
  socket.set_option(asio::ip::tcp::no_delay(true), error);
  throw_if_failed(error, "cannot set no_delay on", port_name);
  return socket;
}

void close_stream(asio::serial_port& port) noexcept {
  discard_unsent_bytes(port);
  std::error_code ignored;
  port.close(ignored);
}

void close_stream(asio::ip::tcp::socket& socket) noexcept {
  std::error_code ignored;
  socket.close(ignored);
}

}  // namespace ondos::detail
