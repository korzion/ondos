#include "board_link.h"

#include <utility>

#include "log.h"
#include "ondos/clock.h"

namespace ondos::bridge {

BoardLink::BoardLink(EventLoop& loop, std::string port_name, SerialLinkOpener open_link, BoardLinkHandlers handlers)
    : loop_(loop),
      port_name_(std::move(port_name)),
      open_link_(std::move(open_link)),
      handlers_(std::move(handlers)) {}

BoardLink::~BoardLink() { close(); }

void BoardLink::close() {
  cancel_timer(loop_, reconnect_timer_);
  port_.reset();
}

bool BoardLink::send_e_stop() {
  is_e_stop_unconfirmed_ = true;
  if (!port_) {
    log_warning("e_stop not sent, the serial port is not available; it is sent first after reconnecting");
    return false;
  }
  write_e_stop();
  return true;
}

void BoardLink::report_e_stop_state(bool is_e_stop) {
  if (!is_e_stop || !is_e_stop_unconfirmed_) {
    return;
  }
  const double written_ms_ago = (now_s() - e_stop_written_at_s_) * 1000.0;
  if (written_ms_ago >= static_cast<double>(kMinEStopReportDelay.count())) {
    is_e_stop_unconfirmed_ = false;
  }
}

void BoardLink::open() {
  std::unique_ptr<SerialLink> port = open_link_(port_name_);
  frame_reader_ = FrameReader();
  port->write(Bytes{kFrameDelimiter});
  port_ = std::move(port);
  if (is_e_stop_unconfirmed_) {
    write_e_stop();
    log_warning("sent the saved e_stop after reconnecting");
  }
  port_->start_reading([this](const std::uint8_t* data, std::size_t size) { receive(data, size); },
                       [this](const std::error_code& error) { lose_port(error); });
}

bool BoardLink::write(Bytes bytes) {
  if (!port_) {
    return false;
  }
  port_->write(std::move(bytes));
  return true;
}

void BoardLink::write_e_stop() {
  write(frame_packet(command_packet(ondos::SerialCommand::EStop)));
  e_stop_written_at_s_ = now_s();
}

void BoardLink::receive(const std::uint8_t* data, std::size_t size) {
  for (const Bytes& payload : frame_reader_.feed(data, size)) {
    handlers_.on_payload(payload);
  }
}

void BoardLink::lose_port(const std::error_code& error) {
  log_warning("serial port " + port_name_ + " lost (" + error.message() + "), reconnecting");
  port_.reset();
  schedule_reconnect();
}

void BoardLink::schedule_reconnect() {
  reconnect_timer_ = loop_.call_after(kReconnectInterval, [this] { reconnect(); });
}

void BoardLink::reconnect() {
  reconnect_timer_.reset();
  try {
    open();
  } catch (const std::system_error&) {
    schedule_reconnect();  // silent: the loss was logged
    return;
  }
  log_info("serial port " + port_name_ + " reconnected");
  handlers_.on_reconnected();
}

}  // namespace ondos::bridge
