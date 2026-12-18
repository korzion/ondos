#include "serial_connection.h"

#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/post.hpp>
#include <asio/write.hpp>
#include <utility>

#include "open_stream.h"

namespace ondos::detail {

SerialConnection::SerialConnection(asio::io_context& io, Stream stream)
    : stream_(std::move(stream)), write_timer_(io) {}

bool SerialConnection::is_open() const { return is_open_; }

void SerialConnection::start_reading(ReceiveHandler on_receive, ErrorHandler on_error) {
  if (!is_open_ && !early_error_) {
    return;  // closed by close()
  }
  on_receive_ = std::move(on_receive);
  on_error_ = std::move(on_error);
  if (early_error_) {
    post_early_error();
    return;
  }
  if (!std::exchange(has_started_reading_, true)) {
    read_next();
  }
}

void SerialConnection::read_next() {
  std::visit(
      [this](auto& stream) {
        stream.async_read_some(asio::buffer(read_buffer_),
                               [self = shared_from_this()](const std::error_code& error, std::size_t size) {
                                 self->on_read(error, size);
                               });
      },
      stream_);
}

void SerialConnection::on_read(const std::error_code& error, std::size_t size) {
  if (!is_open_) {
    return;
  }
  if (error) {
    fail(error);
    return;
  }
  // The next read goes first: if the handler throws, reading goes on.
  const auto buffer_end = read_buffer_.begin() + static_cast<std::ptrdiff_t>(size);
  const std::vector<std::uint8_t> received(read_buffer_.begin(), buffer_end);
  read_next();
  deliver(received);
}

void SerialConnection::deliver(const std::vector<std::uint8_t>& received) {
  const ReceiveHandler handler = on_receive_;  // a copy: the handler may replace itself with start_reading
  if (handler) {
    handler(received.data(), received.size());
  }
}

void SerialConnection::write(std::vector<std::uint8_t> bytes) {
  if (!is_open_ || bytes.empty()) {
    return;
  }
  write_queue_.push_back(std::move(bytes));
  if (write_queue_.size() == 1) {
    write_front();
  }
}

void SerialConnection::write_front() {
  arm_write_timeout();
  std::visit(
      [this](auto& stream) {
        asio::async_write(stream, asio::buffer(write_queue_.front()),
                          [self = shared_from_this()](const std::error_code& error, std::size_t) {
                            self->on_write(error);
                          });
      },
      stream_);
}

void SerialConnection::on_write(const std::error_code& error) {
  if (!is_open_) {
    return;
  }
  disarm_write_timeout();
  if (error) {
    fail(error);
    return;
  }
  write_queue_.pop_front();
  if (!write_queue_.empty()) {
    write_front();
  }
}

void SerialConnection::arm_write_timeout() {
  write_timer_.expires_after(kWriteTimeout);
  write_timer_.async_wait(
      [self = shared_from_this()](const std::error_code& error) { self->on_write_timeout(error); });
}

void SerialConnection::disarm_write_timeout() { write_timer_.expires_at(asio::steady_timer::time_point::max()); }

void SerialConnection::on_write_timeout(const std::error_code& error) {
  if (error || !is_open_) {
    return;
  }
  // An expiry handler that was already queued when the write completed arrives without an error. The expiry was
  // moved on then (disarm, or the timer of the next write), so it must not fail a later write or an idle port.
  if (write_timer_.expiry() > asio::steady_timer::clock_type::now()) {
    return;
  }
  fail(asio::error::timed_out);
}

void SerialConnection::fail(const std::error_code& error) {
  shut_down();
  if (has_started_reading_) {
    report_error(error);
  } else {
    early_error_ = error;
  }
}

void SerialConnection::shut_down() {
  is_open_ = false;
  std::visit([](auto& stream) { close_stream(stream); }, stream_);
  write_timer_.cancel();
  // write_queue_ stays: the write that is in progress may still be using its memory.
}

void SerialConnection::close() {
  early_error_.reset();
  on_receive_ = nullptr;
  on_error_ = nullptr;
  shut_down();
}

void SerialConnection::post_early_error() {
  asio::post(write_timer_.get_executor(), [self = shared_from_this()] { self->report_early_error(); });
}

void SerialConnection::report_early_error() {
  if (!early_error_) {
    return;  // close() came first
  }
  const std::error_code error = *std::exchange(early_error_, std::nullopt);
  report_error(error);
}

void SerialConnection::report_error(const std::error_code& error) {
  const ErrorHandler handler = std::move(on_error_);
  on_receive_ = nullptr;
  on_error_ = nullptr;
  if (handler) {
    handler(error);
  }
}

}  // namespace ondos::detail
