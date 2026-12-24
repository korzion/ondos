#include "pretend_board.h"

#include <algorithm>
#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/write.hpp>
#include <cmath>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace ondos::pretend {
namespace {

constexpr std::size_t kMaxQueuedWrites = 256;

std::chrono::steady_clock::duration duration_from_seconds(double seconds) {
  return std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
}

void append_bytes(bridge::Bytes& dest, const bridge::Bytes& chunk) {
  dest.insert(dest.end(), chunk.begin(), chunk.end());
}

}  // namespace

PretendBoard::PretendBoard(asio::io_context& io, const PretendOptions& options)
    : platform_(options.is_glove_connected, options.is_verbose),
      period_(Clock::duration{1}),
      gap_every_(duration_from_seconds(options.gap_every_s)),
      gap_duration_(duration_from_seconds(options.gap_ms / 1000.0)),
      start_time_(Clock::now()),
      acceptor_(io),
      socket_(io),
      send_timer_(io) {
  if (!std::isfinite(options.rate_hz) || options.rate_hz <= 0.0) {
    throw std::invalid_argument("rate_hz must be finite and positive");
  }
  period_ = std::max(Clock::duration{1}, duration_from_seconds(1.0 / options.rate_hz));
  const asio::ip::tcp::endpoint endpoint(asio::ip::address_v4::loopback(), options.port);
  acceptor_.open(endpoint.protocol());
#ifndef _WIN32
  // On Windows, SO_REUSEADDR lets a second instance bind a port already in use instead of failing.
  acceptor_.set_option(asio::ip::tcp::acceptor::reuse_address(true));
#endif
  acceptor_.bind(endpoint);
  acceptor_.listen();
}

PretendBoard::~PretendBoard() { stop(); }

std::uint16_t PretendBoard::local_port() const { return acceptor_.local_endpoint().port(); }

void PretendBoard::start() {
  if (is_stopped_) {
    return;
  }
  start_accept();
}

void PretendBoard::stop() {
  is_stopped_ = true;
  ++session_id_;
  has_connection_ = false;
  is_writing_ = false;
  send_timer_.cancel();
  std::error_code ignored;
  acceptor_.close(ignored);
  socket_.close(ignored);
  write_queue_.clear();
}

double PretendBoard::elapsed_s(Clock::time_point now) const {
  return std::chrono::duration<double>(now - start_time_).count();
}

void PretendBoard::start_accept() {
  if (is_stopped_) {
    return;
  }
  acceptor_.async_accept(socket_, [this](const std::error_code& error) {
    if (is_stopped_ || error == asio::error::operation_aborted) {
      return;
    }
    if (error) {
      std::clog << "pretend_esp32: accept error: " << error.message() << '\n';
      start_accept();
      return;
    }
    std::error_code ignored;
    socket_.set_option(asio::ip::tcp::no_delay(true), ignored);
    std::clog << "pretend_esp32: bridge connected\n";
    begin_session();
  });
}

void PretendBoard::begin_session() {
  has_connection_ = true;
  const std::uint64_t id = ++session_id_;
  frame_reader_ = bridge::FrameReader{};
  write_queue_.clear();
  is_writing_ = false;
  seq_ = 0;

  const Clock::time_point now = Clock::now();
  next_tick_ = now;
  next_status_ = now;
  if (gap_every_.count() > 0) {
    next_gap_ = now + gap_every_;
  } else {
    next_gap_.reset();
  }

  start_read(id);
  on_tick(id);
}

void PretendBoard::end_session() {
  if (!has_connection_) {
    return;
  }
  has_connection_ = false;
  is_writing_ = false;
  ++session_id_;
  send_timer_.cancel();
  std::error_code ignored;
  socket_.shutdown(asio::ip::tcp::socket::shutdown_both, ignored);
  socket_.close(ignored);
  write_queue_.clear();

  if (!is_stopped_) {
    std::clog << "pretend_esp32: bridge disconnected, waiting for the next one\n";
    start_accept();
  }
}

void PretendBoard::start_read(std::uint64_t session_id) {
  socket_.async_read_some(asio::buffer(read_buffer_), [this, session_id](const std::error_code& error, std::size_t n) {
    if (is_stopped_ || session_id != session_id_) {
      return;
    }
    if (error) {
      end_session();
      return;
    }
    const std::size_t before_broken = frame_reader_.broken_frames();
    const double now_s = elapsed_s(Clock::now());
    for (const bridge::Bytes& payload : frame_reader_.feed(read_buffer_.data(), n)) {
      platform_.on_payload(payload, now_s);
    }
    if (frame_reader_.broken_frames() > before_broken) {
      std::clog << "pretend_esp32: broken frames so far: " << frame_reader_.broken_frames() << '\n';
    }
    start_read(session_id);
  });
}

void PretendBoard::schedule_tick(std::uint64_t session_id) {
  send_timer_.expires_at(next_tick_);
  send_timer_.async_wait([this, session_id](const std::error_code& error) {
    if (is_stopped_ || session_id != session_id_ || error == asio::error::operation_aborted) {
      return;
    }
    on_tick(session_id);
  });
}

void PretendBoard::on_tick(std::uint64_t session_id) {
  if (is_stopped_ || session_id != session_id_) {
    return;
  }

  const Clock::time_point now = Clock::now();
  next_tick_ += period_;
  if (now - next_tick_ >= period_) {  // fell behind: start again from now (main.cpp sendPlatformState)
    next_tick_ = now;
  }

  if (next_gap_.has_value() && now >= *next_gap_) {
    const auto gap_ms = std::chrono::duration_cast<std::chrono::milliseconds>(gap_duration_).count();
    std::clog << "pretend_esp32: gap of " << gap_ms << " ms\n";
    next_gap_ = now + gap_every_;
    next_tick_ = now + gap_duration_;
    schedule_tick(session_id);
    return;
  }

  const double now_s = elapsed_s(now);
  platform_.step(now_s);

  bridge::Bytes out = bridge::frame_packet(platform_.platform_state(now_s));
  if (platform_.is_glove_connected()) {
    append_bytes(out, bridge::frame_packet(platform_.glove_data(seq_, now_s)));
    ++seq_;
    if (now >= next_status_) {
      append_bytes(out, bridge::frame_packet(PretendPlatform::glove_status()));
      next_status_ = now + duration_from_seconds(kGloveStatusPeriodS);
    }
  }

  enqueue_write(std::move(out), session_id);
  if (!is_stopped_ && session_id == session_id_) {
    schedule_tick(session_id);
  }
}

void PretendBoard::enqueue_write(bridge::Bytes bytes, std::uint64_t session_id) {
  if (write_queue_.size() >= kMaxQueuedWrites) {
    end_session();
    return;
  }
  write_queue_.push_back(std::move(bytes));
  if (!is_writing_) {
    do_write(session_id);
  }
}

void PretendBoard::do_write(std::uint64_t session_id) {
  // Move the front buffer into shared ownership so clear() in stop()/end_session() cannot free an active write buffer.
  auto buffer = std::make_shared<bridge::Bytes>(std::move(write_queue_.front()));
  write_queue_.pop_front();
  is_writing_ = true;
  asio::async_write(socket_, asio::buffer(*buffer),
                    [this, session_id, buffer](const std::error_code& error, std::size_t) {
                      if (is_stopped_ || session_id != session_id_) {
                        return;
                      }
                      is_writing_ = false;
                      if (error) {
                        end_session();
                        return;
                      }
                      if (!write_queue_.empty()) {
                        do_write(session_id);
                      }
                    });
}

}  // namespace ondos::pretend
