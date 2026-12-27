// Runs the stand-ins for the other programs (fixtures/) next to a test in which a person uses the app, and collects
// the commands that arrive.
//
// ASSUMPTION: the test reads cs/command itself in place of mosquitto_sub, so that it can time each command against
// its click (rule 9, recorded in #90).
//
// The loop has its own thread while the test runs, so the stand-ins go on and arrival times stay right while the test
// waits for the person or the terminal holds back its output (selecting text in a Windows console does that).
#pragma once

#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "run_test/command_timing.h"

namespace ondos::control_station::requirement_tests {

class StandInLoop {
 public:
  explicit StandInLoop(const BusOptions& broker);

  // For the stand-ins: make and start them on it before run_while().
  [[nodiscard]] EventLoop& loop();

  // Runs the loop in its own thread until test() returns or throws. Throws std::runtime_error, without calling
  // test(), if no broker answers.
  void run_while(const std::function<void()>& test);

  // Called by test(): runs the task in the loop's thread, where the stand-ins must be used.
  void post(EventLoop::Task task);

  // As post, but waits for the task and returns its result. Throws std::runtime_error if the loop has ended.
  template <typename Task>
  auto ask(Task task) -> decltype(task()) {
    const auto shared_task = std::make_shared<std::packaged_task<decltype(task())()>>(std::move(task));
    auto result = shared_task->get_future();
    post([shared_task] { (*shared_task)(); });
    if (result.wait_for(kAnswerLimit) != std::future_status::ready) {
      throw std::runtime_error("the stand-ins of the test stopped: " + problem());
    }
    return result.get();
  }

  // Every cs/command so far, in the order of arrival, also from a wrong writer or with wrong fields.
  [[nodiscard]] std::vector<ReceivedCommand> commands() const;
  [[nodiscard]] std::vector<ReceivedCommand> commands_between(double start_s, double end_s) const;

  // Why commands may be missing or late: the connection was lost, or the loop ended with an error. Empty if neither
  // happened.
  [[nodiscard]] std::string problem() const;

 private:
  static constexpr std::chrono::seconds kAnswerLimit{5};

  void run();  // the thread
  void watch_connection();
  [[nodiscard]] bool has_connected() const;

  EventLoop loop_;
  Bus bus_;
  mutable std::mutex mutex_;  // for the members below, which both threads use
  std::vector<ReceivedCommand> commands_;
  bool has_connected_ = false;
  std::string problem_;
};

}  // namespace ondos::control_station::requirement_tests
