// A Mosquitto broker of its own for one test process, on a free local port, so the real Bus is tested against a real
// broker and never against the station broker or another test's broker. The path of the mosquitto program comes
// from CMake (ONDOS_MOSQUITTO_EXECUTABLE); without it the bus tests are skipped.
#pragma once

#include <memory>
#include <string>

namespace ondos::testing {

class TestBroker {
 public:
  TestBroker();
  ~TestBroker();
  TestBroker(const TestBroker&) = delete;
  TestBroker& operator=(const TestBroker&) = delete;
  TestBroker(TestBroker&&) = delete;
  TestBroker& operator=(TestBroker&&) = delete;

  // False when CMake found no mosquitto program; the caller skips its test.
  [[nodiscard]] static bool is_available();

  // Starts the broker and returns when it accepts connections; throws std::runtime_error if it does not.
  void start();
  // Stops the broker; its retained messages are gone (no persistence).
  void stop();

  [[nodiscard]] int port() const { return port_; }

 private:
  struct Process;
  int port_;
  std::unique_ptr<Process> process_;
};

}  // namespace ondos::testing
