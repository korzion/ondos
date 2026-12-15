// One event loop per program (IF-03, PORTING.md section 4): serial data, bus messages and timers are handled one
// after another in one thread, so the program needs no locks. Blocking work runs in a helper thread and hands its
// result to the loop with post() (or LatestOnly for high-rate data).
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>

namespace asio {
class io_context;
}  // namespace asio

namespace ondos {

// How long tasks handed in with post() waited in the queue before they ran.
struct QueueWait {
  std::uint64_t task_count = 0;
  double last_ms = 0.0;
  double mean_ms = 0.0;
  double max_ms = 0.0;
};

class EventLoop {
 public:
  using Task = std::function<void()>;
  using TimerId = std::uint64_t;

  EventLoop();
  ~EventLoop();
  EventLoop(const EventLoop&) = delete;
  EventLoop& operator=(const EventLoop&) = delete;
  EventLoop(EventLoop&&) = delete;
  EventLoop& operator=(EventLoop&&) = delete;

  // Runs tasks, timers and I/O in the calling thread (the loop thread) until stop(). May be called again after stop()
  // or after a task threw: queued tasks and timers stay and run then.
  void run();

  // Ends run() after the current task. Any thread.
  void stop();

  // Runs the task in the loop thread. Any thread; this is how helper threads hand over results.
  void post(Task task);

  // Timers. Only from the thread that runs run(), or will run it (main() sets timers up before run()).
  // call_every keeps a fixed rate and skips ticks that were missed; its period must be positive
  // (std::invalid_argument otherwise). A task that throws ends run() with that exception.
  TimerId call_after(std::chrono::milliseconds delay, Task task);
  TimerId call_every(std::chrono::milliseconds period, Task task);
  void cancel(TimerId timer);

  [[nodiscard]] bool is_loop_thread() const;
  [[nodiscard]] QueueWait queue_wait() const;

  // The Asio context behind the loop, for the Bus socket and the SerialPort.
  asio::io_context& io_context();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

}  // namespace ondos
