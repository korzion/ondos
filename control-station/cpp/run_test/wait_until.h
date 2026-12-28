// Waits for something that another program does, for tests that do not run an event loop at that moment.
#pragma once

#include <chrono>
#include <thread>

namespace ondos::control_station::requirement_tests {

constexpr std::chrono::milliseconds kWaitPollPeriod{50};

// Checks the condition again and again; true once it holds, false if it does not hold within the time limit.
template <typename Condition>
bool wait_until(Condition is_reached, std::chrono::milliseconds limit) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  while (!is_reached()) {
    if (std::chrono::steady_clock::now() >= deadline) {
      return false;
    }
    std::this_thread::sleep_for(kWaitPollPeriod);
  }
  return true;
}

}  // namespace ondos::control_station::requirement_tests
