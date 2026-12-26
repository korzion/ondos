// The USB serial link to the ESP32 (A.5 SerialHandler side of the bridge): owns the port and the frame reader,
// reconnects after a loss, and keeps an e_stop that may not have arrived until the board reports it.
#pragma once

#include <chrono>
#include <functional>
#include <memory>
#include <string>

#include "e_stop_timing.h"
#include "frame_reader.h"
#include "ondos/event_loop.h"
#include "packets.h"
#include "serial_link.h"
#include "timers.h"

namespace ondos::bridge {

inline constexpr std::chrono::milliseconds kReconnectInterval{1000};  // A.8: retry the port about once a second

// The USB of the ESP32 can stop sending while the port stays open and no read or write fails, so the port is opened
// again after this long without a complete packet. The board sends 50 packets a second. The time is longer than a
// start of the board, because opening the port may restart it.
inline constexpr std::chrono::milliseconds kSilentPortTimeout{3000};

struct BoardLinkHandlers {
  std::function<void(const Bytes& payload)> on_payload;  // one complete, CRC-checked payload from the board
  std::function<void()> on_reconnected;                  // the port is open again (the bridge sends Settings)
};

class BoardLink {
 public:
  BoardLink(EventLoop& loop, std::string port_name, SerialLinkOpener open_link, BoardLinkHandlers handlers);
  ~BoardLink();
  BoardLink(const BoardLink&) = delete;
  BoardLink& operator=(const BoardLink&) = delete;

  // Opens the port; throws std::system_error if it cannot be opened. A new reader drops the half frame of the old
  // port. The 0x00 first ends a partial frame the ESP32 may still hold from the last connection, so the first real
  // frame is not rejected.
  void open();

  // Cancels the reconnect and closes the port.
  void close();

  // Writes the packet if the port is open; false (dropped) if not. Live data that arrives late is worse than none,
  // so nothing is kept for later.
  template <typename Packet>
  bool send(const Packet& packet) {
    return write(frame_packet(packet));
  }

  // Writes the e_stop now if the port is open, and again as the first packet after every reconnect until the board
  // reports is_e_stop = true. Returns whether it was written now.
  bool send_e_stop();

  // Called with is_e_stop of every PlatformState the board reports.
  void report_e_stop_state(bool is_e_stop);

 private:
  bool write(Bytes bytes);
  void write_e_stop();
  void receive(const std::uint8_t* data, std::size_t size);
  void lose_port(const std::string& reason);
  void watch_for_silence();
  void schedule_reconnect();
  void reconnect();

  EventLoop& loop_;
  const std::string port_name_;
  const SerialLinkOpener open_link_;
  const BoardLinkHandlers handlers_;
  FrameReader frame_reader_;
  OptionalTimer reconnect_timer_;
  OptionalTimer silence_timer_;       // runs out when an open port sent no complete packet for kSilentPortTimeout
  bool has_received_packet_ = false;  // a board that never sent one is left alone

  // An e_stop counts as delivered only when the board reports is_e_stop = true: SerialPort::write() only queues the
  // bytes and reports nothing, so a written e_stop may still be lost with the port.
  bool is_e_stop_unconfirmed_ = false;
  double e_stop_written_at_s_ = 0.0;  // now_s() of the last write of the e_stop; a report needs an open port, and
                                      // an unconfirmed e_stop is written whenever a port opens

  std::unique_ptr<SerialLink> port_;  // last: the port is destroyed first, its handlers use the members above
};

}  // namespace ondos::bridge
