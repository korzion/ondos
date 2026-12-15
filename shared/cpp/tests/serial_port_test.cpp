// Tests of SerialPort (#260). The stream is a TCP connection to a peer inside the test ("socket://127.0.0.1:<port>",
// like the URL handler of pyserial); on Linux a pseudo terminal also exercises the real serial port path.
//
// The fake EventLoop of shared_fakes never runs its io_context, so the tests construct an EventLoop and drive
// loop.io_context() themselves: run_until() runs it in short steps until a condition holds or a time limit passes.
#include <gtest/gtest.h>

#include <algorithm>
#include <asio/buffer.hpp>
#include <asio/error.hpp>
#include <asio/io_context.hpp>
#include <asio/ip/tcp.hpp>
#include <asio/read.hpp>
#include <asio/write.hpp>
#include <chrono>
#include <cstdint>
#include <memory>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>

#include <cerrno>
#include <cstdlib>
#endif

#include "ondos/event_loop.h"
#include "ondos/serial_port.h"

namespace ondos {
namespace {

using Bytes = std::vector<std::uint8_t>;
using Errors = std::vector<std::error_code>;
using std::chrono::milliseconds;

constexpr std::chrono::seconds kWaitLimit(5);
constexpr milliseconds kStep(5);
// Longer than the write timeout (100 ms), so a timeout that should not happen would show up.
constexpr milliseconds kQuietTime(300);
constexpr unsigned kBaudRate = 921600;
// Far more than the socket buffers of both sides take, so the peer not reading makes the write stuck.
constexpr std::size_t kStuckWriteBytes = 64U * 1024U * 1024U;

// Runs the loop's io_context in short steps until is_done() holds (true) or the limit passes (false).
template <typename Condition>
bool run_until(EventLoop& loop, Condition is_done, std::chrono::steady_clock::duration limit = kWaitLimit) {
  asio::io_context& io = loop.io_context();
  const auto end = std::chrono::steady_clock::now() + limit;
  while (!is_done()) {
    if (std::chrono::steady_clock::now() >= end) {
      return false;
    }
    io.restart();  // a handler that threw leaves the context stopped
    if (io.run_one_for(kStep) == 0) {
      std::this_thread::yield();
    }
  }
  return true;
}

void run_for(EventLoop& loop, std::chrono::steady_clock::duration duration) {
  run_until(loop, [] { return false; }, duration);
}

// Bytes that differ per seed; with enough of them all 256 values (0x00 and 0xFF too) appear.
Bytes pattern(std::size_t size, std::size_t seed = 0) {
  Bytes bytes(size);
  for (std::size_t i = 0; i < size; ++i) {
    bytes[i] = static_cast<std::uint8_t>(seed * 31U + i * 7U);
  }
  return bytes;
}

Bytes all_byte_values() {
  Bytes bytes(256);
  std::iota(bytes.begin(), bytes.end(), std::uint8_t{0});
  return bytes;
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

// The other end of the connection: listens on an ephemeral loopback port and uses synchronous calls.
class Peer {
 public:
  Peer() : acceptor_(io_, asio::ip::tcp::endpoint(asio::ip::address_v4::loopback(), 0)), socket_(io_) {}

  [[nodiscard]] std::string port_name() const {
    return "socket://127.0.0.1:" + std::to_string(acceptor_.local_endpoint().port());
  }
  // The SerialPort has connected already (the connection waits in the backlog), so this does not block.
  void accept() { acceptor_.accept(socket_); }
  void stop_listening() { acceptor_.close(); }
  void disconnect() { socket_.close(); }
  void send(const Bytes& bytes) { asio::write(socket_, asio::buffer(bytes)); }
  // For a port that is closed: the connection may be reset already, which is not what the test looks at.
  void send_ignoring_errors(const Bytes& bytes) {
    std::error_code ignored;
    asio::write(socket_, asio::buffer(bytes), ignored);
  }

  // Takes what has arrived so far, without blocking.
  void collect() {
    const std::size_t available = socket_.available();
    if (available == 0) {
      return;
    }
    const std::size_t old_size = received_.size();
    received_.resize(old_size + available);
    asio::read(socket_, asio::buffer(received_.data() + old_size, available));
  }
  [[nodiscard]] const Bytes& received() const { return received_; }

 private:
  asio::io_context io_;
  asio::ip::tcp::acceptor acceptor_;
  asio::ip::tcp::socket socket_;
  Bytes received_;
};

// The error of opening `port_name`, or nothing if it did not throw.
std::optional<std::system_error> open_failure(EventLoop& loop, const std::string& port_name) {
  try {
    SerialPort port(loop, port_name, kBaudRate);
  } catch (const std::system_error& error) {
    return error;
  }
  return std::nullopt;
}

class SerialPortTest : public ::testing::Test {
 protected:
  void open_port() {
    port_ = std::make_unique<SerialPort>(loop_, peer_.port_name(), kBaudRate);
    peer_.accept();
  }

  // Collects what arrives and what goes wrong.
  void start_reading() {
    port_->start_reading(
        [this](const std::uint8_t* data, std::size_t size) { received_.insert(received_.end(), data, data + size); },
        [this](const std::error_code& error) {
          errors_.push_back(error);
          was_open_in_error_.push_back(port_->is_open());
        });
  }

  void write_stuck() { port_->write(Bytes(kStuckWriteBytes, 0x55)); }

  bool wait_for_received(std::size_t size) {
    return run_until(loop_, [&] { return received_.size() >= size; });
  }
  bool wait_for_peer_to_receive(std::size_t size) {
    return run_until(loop_, [&] {
      peer_.collect();
      return peer_.received().size() >= size;
    });
  }
  bool wait_for_error() {
    return run_until(loop_, [&] { return !errors_.empty(); });
  }

  EventLoop loop_;
  Peer peer_;
  Bytes received_;
  Errors errors_;
  std::vector<bool> was_open_in_error_;
  std::unique_ptr<SerialPort> port_;  // declared last, so it is destroyed first: it must not outlive loop_
};

TEST_F(SerialPortTest, UnknownPortNameThrowsAndNamesThePort) {
  const std::string port_name = "ondos-no-such-port";
  const auto error = open_failure(loop_, port_name);
  ASSERT_TRUE(error.has_value());
  EXPECT_TRUE(contains(error->what(), port_name)) << error->what();
}

TEST_F(SerialPortTest, RefusedConnectionThrowsAndNamesTheEndpoint) {
  const std::string port_name = peer_.port_name();
  peer_.stop_listening();
  const auto error = open_failure(loop_, port_name);
  ASSERT_TRUE(error.has_value());
  EXPECT_TRUE(contains(error->what(), port_name)) << error->what();
}

TEST_F(SerialPortTest, MalformedEndpointsThrowInvalidArgument) {
  const std::vector<std::string> port_names = {"socket://",           "socket://localhost", "socket://:80",
                                               "socket://localhost:", "socket://host:abc",  "socket://host:-1"};
  for (const std::string& port_name : port_names) {
    SCOPED_TRACE(port_name);
    const auto error = open_failure(loop_, port_name);
    ASSERT_TRUE(error.has_value());
    EXPECT_TRUE(error->code() == std::errc::invalid_argument);
    EXPECT_TRUE(contains(error->what(), port_name)) << error->what();
  }
}

TEST_F(SerialPortTest, ReceivedBytesArriveUnchanged) {
  open_port();
  start_reading();
  const Bytes sent = all_byte_values();
  peer_.send(sent);
  ASSERT_TRUE(wait_for_received(sent.size()));
  EXPECT_EQ(received_, sent);
}

TEST_F(SerialPortTest, BytesSentBeforeStartReadingAreDeliveredByTheLoop) {
  open_port();
  const Bytes sent = pattern(100);
  peer_.send(sent);
  run_for(loop_, milliseconds(50));  // the bytes wait in the socket

  start_reading();
  EXPECT_TRUE(received_.empty());  // handlers run in the loop, never inside start_reading
  ASSERT_TRUE(wait_for_received(sent.size()));
  EXPECT_EQ(received_, sent);
}

TEST_F(SerialPortTest, ManyWritesArriveCompleteAndInOrderWithoutRunningTheLoop) {
  constexpr std::size_t kWriteCount = 1000;
  constexpr std::size_t kWriteSize = 32;
  open_port();
  Bytes expected;
  for (std::size_t i = 0; i < kWriteCount; ++i) {
    Bytes chunk = pattern(kWriteSize, i);
    expected.insert(expected.end(), chunk.begin(), chunk.end());
    port_->write(std::move(chunk));  // returns at once; the loop has not run
  }

  ASSERT_TRUE(wait_for_peer_to_receive(expected.size()));
  EXPECT_EQ(peer_.received(), expected);
  EXPECT_TRUE(port_->is_open());
}

TEST_F(SerialPortTest, PeerDisconnectReportsOneErrorAndLaterWritesAreIgnored) {
  open_port();
  start_reading();
  peer_.disconnect();
  ASSERT_TRUE(wait_for_error());
  EXPECT_FALSE(port_->is_open());

  port_->write(pattern(10));
  run_for(loop_, kQuietTime);
  EXPECT_EQ(errors_, Errors{std::error_code(asio::error::eof)});
  EXPECT_EQ(was_open_in_error_, std::vector<bool>{false});
}

TEST_F(SerialPortTest, FailureBeforeStartReadingIsReportedAfterStartReading) {
  open_port();
  write_stuck();  // no one is reading yet
  ASSERT_TRUE(run_until(loop_, [&] { return !port_->is_open(); }));

  start_reading();
  EXPECT_TRUE(errors_.empty());  // reported by the loop, not inside start_reading
  ASSERT_TRUE(wait_for_error());
  run_for(loop_, kQuietTime);
  EXPECT_EQ(errors_, Errors{std::error_code(asio::error::timed_out)});
}

TEST_F(SerialPortTest, CloseDropsPendingWorkAndNoHandlerRunsAfterwards) {
  open_port();
  start_reading();
  write_stuck();
  port_->write(pattern(10));  // queued behind the stuck one
  port_->close();
  EXPECT_FALSE(port_->is_open());

  peer_.send_ignoring_errors(pattern(10));
  port_->close();  // twice
  port_->write(pattern(10));
  run_for(loop_, kQuietTime);  // the write timeout would show up here
  EXPECT_TRUE(received_.empty());
  EXPECT_TRUE(errors_.empty());
}

TEST_F(SerialPortTest, DestroyingThePortWithPendingOperationsIsSafe) {
  open_port();
  start_reading();
  write_stuck();
  port_.reset();

  peer_.send_ignoring_errors(pattern(10));
  run_for(loop_, kQuietTime);
  EXPECT_TRUE(received_.empty());
  EXPECT_TRUE(errors_.empty());
}

TEST_F(SerialPortTest, DestroyingPortAndLoopWithoutRunningTheLoopIsSafe) {
  auto loop = std::make_unique<EventLoop>();
  Peer peer;
  auto port = std::make_unique<SerialPort>(*loop, peer.port_name(), kBaudRate);
  peer.accept();
  port->start_reading([](const std::uint8_t*, std::size_t) {}, [](const std::error_code&) {});
  port->write(Bytes(kStuckWriteBytes, 0x55));
  port.reset();
  loop.reset();
}

TEST_F(SerialPortTest, PortCanBeDestroyedInsideTheReceiveHandler) {
  open_port();
  std::size_t calls = 0;
  port_->start_reading(
      [&](const std::uint8_t*, std::size_t) {
        ++calls;
        port_.reset();
      },
      [&](const std::error_code& error) { errors_.push_back(error); });

  peer_.send(pattern(10));
  ASSERT_TRUE(run_until(loop_, [&] { return calls > 0; }));
  peer_.send_ignoring_errors(pattern(10));
  run_for(loop_, kQuietTime);
  EXPECT_EQ(calls, 1U);
  EXPECT_TRUE(errors_.empty());
}

TEST_F(SerialPortTest, PortCanBeDestroyedInsideTheErrorHandler) {
  open_port();
  std::size_t calls = 0;
  port_->start_reading([](const std::uint8_t*, std::size_t) {},
                       [&](const std::error_code&) {
                         ++calls;
                         port_.reset();
                       });

  peer_.disconnect();
  ASSERT_TRUE(run_until(loop_, [&] { return calls > 0; }));
  run_for(loop_, kQuietTime);
  EXPECT_EQ(calls, 1U);
  EXPECT_EQ(port_, nullptr);
}

TEST_F(SerialPortTest, ThrowingReceiveHandlerDoesNotStopReading) {
  open_port();
  std::size_t calls = 0;
  port_->start_reading(
      [&](const std::uint8_t* data, std::size_t size) {
        received_.insert(received_.end(), data, data + size);
        if (++calls == 1) {
          throw std::runtime_error("handler failed");
        }
      },
      [&](const std::error_code& error) { errors_.push_back(error); });

  const Bytes first = pattern(10, 1);
  const Bytes second = pattern(10, 2);
  peer_.send(first);
  EXPECT_THROW(run_until(loop_, [&] { return false; }), std::runtime_error);  // ends run(), like a task that throws
  peer_.send(second);
  ASSERT_TRUE(wait_for_received(first.size() + second.size()));
  EXPECT_EQ(received_.size(), first.size() + second.size());
  EXPECT_TRUE(errors_.empty());
}

TEST_F(SerialPortTest, SecondStartReadingReplacesTheHandlersAndStartsNoSecondRead) {
  open_port();
  Bytes first_handler_received;
  port_->start_reading(
      [&](const std::uint8_t* data, std::size_t size) {
        first_handler_received.insert(first_handler_received.end(), data, data + size);
      },
      [](const std::error_code&) {});
  start_reading();

  const Bytes sent = pattern(10000);  // more than one read buffer (4096 bytes)
  peer_.send(sent);
  ASSERT_TRUE(wait_for_received(sent.size()));
  run_for(loop_, milliseconds(50));
  EXPECT_EQ(received_, sent);
  EXPECT_TRUE(first_handler_received.empty());
}

TEST_F(SerialPortTest, StuckWriteReportsTimedOut) {
  open_port();
  start_reading();
  write_stuck();
  ASSERT_TRUE(wait_for_error());
  EXPECT_EQ(errors_, Errors{std::error_code(asio::error::timed_out)});
  EXPECT_FALSE(port_->is_open());
}

TEST_F(SerialPortTest, SlowProgramStartDoesNotMakeACompletedWriteLookStuck) {
  open_port();
  start_reading();
  const Bytes sent = pattern(10);
  port_->write(sent);
  // A bridge writes one byte, then connects to the broker before it runs the loop. A sleep is right here: the loop
  // being busy elsewhere for longer than the write timeout is exactly what is tested.
  std::this_thread::sleep_for(kQuietTime);

  ASSERT_TRUE(wait_for_peer_to_receive(sent.size()));
  run_for(loop_, kQuietTime);
  EXPECT_EQ(peer_.received(), sent);
  EXPECT_TRUE(errors_.empty());
  EXPECT_TRUE(port_->is_open());
}

TEST_F(SerialPortTest, IdlePortDoesNotTimeOutAndLaterWritesAreNotAffectedByOldTimers) {
  open_port();
  start_reading();
  const Bytes first = pattern(10, 1);
  const Bytes second = pattern(10, 2);
  port_->write(first);
  ASSERT_TRUE(wait_for_peer_to_receive(first.size()));

  run_for(loop_, kQuietTime);
  port_->write(second);
  ASSERT_TRUE(wait_for_peer_to_receive(first.size() + second.size()));
  run_for(loop_, kQuietTime);
  EXPECT_TRUE(errors_.empty());
  EXPECT_TRUE(port_->is_open());
}

#ifndef _WIN32

// Closes a file descriptor at the end of its scope.
class FileDescriptor {
 public:
  explicit FileDescriptor(int descriptor) : descriptor_(descriptor) {
    if (descriptor_ < 0) {
      throw std::system_error(errno, std::generic_category());
    }
  }
  ~FileDescriptor() { ::close(descriptor_); }
  FileDescriptor(const FileDescriptor&) = delete;
  FileDescriptor& operator=(const FileDescriptor&) = delete;

  [[nodiscard]] int get() const { return descriptor_; }

 private:
  int descriptor_;
};

std::string unlock_and_name(int master) {
  if (::grantpt(master) != 0 || ::unlockpt(master) != 0) {
    throw std::system_error(errno, std::generic_category());
  }
  const char* name = ::ptsname(master);
  if (name == nullptr) {
    throw std::system_error(errno, std::generic_category());
  }
  return name;
}

// A pseudo terminal: SerialPort opens the slave like a serial port, the test plays the device on the master side.
// The test keeps its own slave descriptor open, so the terminal settings stay while the port opens and closes.
class PseudoTerminal {
 public:
  PseudoTerminal()
      : master_(::posix_openpt(O_RDWR | O_NOCTTY | O_NONBLOCK)),
        slave_name_(unlock_and_name(master_.get())),
        slave_(::open(slave_name_.c_str(), O_RDWR | O_NOCTTY)) {}

  [[nodiscard]] const std::string& slave_name() const { return slave_name_; }

  [[nodiscard]] termios settings() const {
    termios settings{};
    EXPECT_EQ(::tcgetattr(slave_.get(), &settings), 0);
    return settings;
  }
  void apply(const termios& settings) const { EXPECT_EQ(::tcsetattr(slave_.get(), TCSANOW, &settings), 0); }

  void send(const Bytes& bytes) const {
    ASSERT_EQ(::write(master_.get(), bytes.data(), bytes.size()), static_cast<ssize_t>(bytes.size()));
  }

  // Takes what the port has written so far, without blocking.
  void collect() {
    std::uint8_t chunk[256];
    ssize_t size = 0;
    while ((size = ::read(master_.get(), chunk, sizeof(chunk))) > 0) {
      received_.insert(received_.end(), chunk, chunk + size);
    }
  }
  [[nodiscard]] const Bytes& received() const { return received_; }

 private:
  FileDescriptor master_;
  std::string slave_name_;
  FileDescriptor slave_;
  Bytes received_;
};

TEST_F(SerialPortTest, PseudoTerminalPassesBytesUnchangedBothWays) {
  PseudoTerminal terminal;
  port_ = std::make_unique<SerialPort>(loop_, terminal.slave_name(), kBaudRate);
  start_reading();
  const Bytes sent = all_byte_values();

  terminal.send(sent);
  ASSERT_TRUE(wait_for_received(sent.size()));
  EXPECT_EQ(received_, sent);

  port_->write(sent);
  ASSERT_TRUE(run_until(loop_, [&] {
    terminal.collect();
    return terminal.received().size() >= sent.size();
  }));
  EXPECT_EQ(terminal.received(), sent);
  EXPECT_TRUE(errors_.empty());
}

TEST_F(SerialPortTest, PseudoTerminalIsRaw8N1WithoutFlowControlAtTheRequestedSpeed) {
  PseudoTerminal terminal;
  termios previous = terminal.settings();
  previous.c_cflag |= CRTSCTS;  // a previous program may have left it on
  terminal.apply(previous);

  port_ = std::make_unique<SerialPort>(loop_, terminal.slave_name(), kBaudRate);

  const termios settings = terminal.settings();
  EXPECT_EQ(cfgetispeed(&settings), static_cast<speed_t>(B921600));
  EXPECT_EQ(cfgetospeed(&settings), static_cast<speed_t>(B921600));
  EXPECT_EQ(settings.c_cflag & CSIZE, static_cast<tcflag_t>(CS8));
  EXPECT_EQ(settings.c_cflag & (PARENB | CSTOPB | CRTSCTS), 0U);
  EXPECT_EQ(settings.c_lflag & (ICANON | ECHO | ISIG), 0U);
  EXPECT_EQ(settings.c_oflag & OPOST, 0U);
  EXPECT_EQ(settings.c_iflag & (IXON | IXOFF | ICRNL | INLCR | IGNCR), 0U);
}

TEST_F(SerialPortTest, PseudoTerminalWithUnsupportedBaudRateThrows) {
  PseudoTerminal terminal;
  constexpr unsigned kNotABaudRate = 12345;
  EXPECT_THROW(SerialPort(loop_, terminal.slave_name(), kNotABaudRate), std::system_error);
}

#endif  // _WIN32

}  // namespace
}  // namespace ondos
