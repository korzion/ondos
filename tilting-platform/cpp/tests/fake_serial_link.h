// A serial port for the tests: records what the bridge writes, lets a test deliver bytes and pull the cable, and can
// refuse to open.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "frame_reader.h"
#include "packets.h"
#include "serial_link.h"

namespace ondos::bridge {

// What a test sees of one opened port. FakeSerialPorts keeps it, so it stays after the bridge dropped the port.
struct FakePortLog {
  Bytes written;
  SerialLink::ReceiveHandler on_receive;
  SerialLink::ErrorHandler on_error;
  bool is_open = true;  // false once the bridge destroyed its link
};

class FakeSerialPorts;

class FakeSerialLink final : public SerialLink {
 public:
  FakeSerialLink(FakeSerialPorts& ports, FakePortLog& log) : ports_(ports), log_(log) {}
  ~FakeSerialLink() override { log_.is_open = false; }

  void start_reading(ReceiveHandler on_receive, ErrorHandler on_error) override {
    log_.on_receive = std::move(on_receive);
    log_.on_error = std::move(on_error);
  }

  void write(std::vector<std::uint8_t> bytes) override;

 private:
  FakeSerialPorts& ports_;
  FakePortLog& log_;
};

// The opener the bridge gets: every successful open makes a new port, the last one is the one a test talks to.
class FakeSerialPorts {
 public:
  [[nodiscard]] SerialLinkOpener opener() {
    return [this](const std::string& port_name) -> std::unique_ptr<SerialLink> {
      ++open_attempt_count_;
      if (!can_open_) {
        throw std::system_error(std::make_error_code(std::errc::no_such_file_or_directory),
                                "cannot open " + port_name);
      }
      logs_.emplace_back();
      return std::make_unique<FakeSerialLink>(*this, logs_.back());
    };
  }

  void set_can_open(bool can_open) { can_open_ = can_open; }

  // Runs after every write on any port, to see what else happened before it.
  void set_on_write(std::function<void()> on_write) { on_write_ = std::move(on_write); }

  [[nodiscard]] std::size_t open_attempt_count() const { return open_attempt_count_; }
  [[nodiscard]] std::size_t open_count() const { return logs_.size(); }
  [[nodiscard]] FakePortLog& port(std::size_t index) { return logs_.at(index); }
  [[nodiscard]] FakePortLog& latest() { return logs_.back(); }

  // The board sends these bytes on the latest port.
  void deliver(const Bytes& bytes) {
    const auto on_receive = latest().on_receive;  // a copy: the handler may drop the port
    on_receive(bytes.data(), bytes.size());
  }

  // The cable is pulled from the latest port: the port is closed, on_error runs.
  void pull_cable() {
    const auto on_error = latest().on_error;  // a copy: the handler destroys the port
    on_error(std::make_error_code(std::errc::io_error));
  }

  // Everything written to any port since the last call, in order.
  Bytes take_written() { return std::exchange(all_written_, Bytes{}); }

 private:
  friend class FakeSerialLink;

  std::deque<FakePortLog> logs_;  // a deque: the references to the logs stay valid
  Bytes all_written_;
  std::size_t open_attempt_count_ = 0;
  bool can_open_ = true;
  std::function<void()> on_write_;
};

inline void FakeSerialLink::write(std::vector<std::uint8_t> bytes) {
  log_.written.insert(log_.written.end(), bytes.begin(), bytes.end());
  ports_.all_written_.insert(ports_.all_written_.end(), bytes.begin(), bytes.end());
  if (ports_.on_write_) {
    ports_.on_write_();
  }
}

// ---- reading what was written

// A field of a packed packet cannot be bound to a reference with gcc, which is what EXPECT_EQ does: pass a copy.
template <typename Field>
Field value_of(Field field) {
  return field;
}

inline std::vector<Bytes> payloads_of(const Bytes& written) {
  FrameReader reader;
  return reader.feed(written.data(), written.size());
}

// "HostState", "TargetTilt", "Warning", "Settings", "Command:e_stop" and so on, one per frame of the bytes.
inline std::string describe(const Bytes& payload) {
  switch (payload.front()) {
    case serial::MSG_HOST_STATE:
      return "HostState";
    case serial::MSG_TARGET_TILT:
      return "TargetTilt";
    case serial::MSG_WARNING:
      return "Warning";
    case serial::MSG_SETTINGS:
      return "Settings";
    case serial::MSG_INJECT_GLOVE_DATA:
      return "InjectGloveData";
    case serial::MSG_COMMAND:
      break;
    default:
      return "unknown";
  }
  switch (static_cast<ondos::SerialCommand>(payload.at(1))) {
    case ondos::SerialCommand::EStop:
      return "Command:e_stop";
    case ondos::SerialCommand::ClearEStop:
      return "Command:clear_e_stop";
    case ondos::SerialCommand::CalibrateGlove:
      return "Command:calibrate_glove";
  }
  return "Command:unknown";
}

inline std::vector<std::string> names_of(const Bytes& written) {
  std::vector<std::string> names;
  for (const Bytes& payload : payloads_of(written)) {
    names.push_back(describe(payload));
  }
  return names;
}

}  // namespace ondos::bridge
