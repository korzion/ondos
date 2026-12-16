// A TCP proxy between a Bus and the test broker, for faults the broker cannot make by itself: it can lose what the
// clients send, so the broker never acknowledges it, and cut every connection (review of #353).
#pragma once

#include <memory>
#include <string>

namespace ondos::testing {

class TestProxy {
 public:
  explicit TestProxy(int broker_port);
  ~TestProxy();
  TestProxy(const TestProxy&) = delete;
  TestProxy& operator=(const TestProxy&) = delete;
  TestProxy(TestProxy&&) = delete;
  TestProxy& operator=(TestProxy&&) = delete;

  [[nodiscard]] int port() const;

  // From now on the bytes the clients send are thrown away; the broker's bytes still reach the clients.
  void lose_client_data();
  // Closes every connection and refuses new ones until reopen(). Returns when it is done.
  void cut();
  // Accepts connections again and passes every byte.
  void reopen();
  // Every byte the clients have sent so far, also the ones thrown away.
  [[nodiscard]] std::string bytes_from_clients() const;

 private:
  struct State;
  std::unique_ptr<State> state_;
};

}  // namespace ondos::testing
