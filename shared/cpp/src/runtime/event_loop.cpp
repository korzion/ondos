// EventLoop on an Asio io_context (#267, PORTING.md section 4): one thread runs tasks, timers and socket I/O.
#include "ondos/event_loop.h"

#include <algorithm>
#include <asio/executor_work_guard.hpp>
#include <asio/io_context.hpp>
#include <asio/post.hpp>
#include <asio/steady_timer.hpp>
#include <atomic>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include "ondos/clock.h"

namespace ondos {

struct EventLoop::Impl {
  // Declared first, destroyed last: the timers and the work guard refer to it.
  asio::io_context io;
  asio::executor_work_guard<asio::io_context::executor_type> keep_running = asio::make_work_guard(io);

  std::atomic<std::thread::id> loop_thread{};

  mutable std::mutex wait_mutex;
  QueueWait wait;

  // Loop thread only.
  struct Timer {
    asio::steady_timer timer;
    MonotonicClock::duration period{};  // zero for call_after
    Task task;
  };
  std::map<TimerId, std::unique_ptr<Timer>> timers;
  TimerId next_timer = 1;

  void record_wait(MonotonicClock::time_point posted_at) {
    const double ms = std::chrono::duration<double, std::milli>(MonotonicClock::now() - posted_at).count();
    const std::lock_guard<std::mutex> lock(wait_mutex);
    ++wait.task_count;
    wait.last_ms = ms;
    wait.mean_ms += (ms - wait.mean_ms) / static_cast<double>(wait.task_count);
    wait.max_ms = std::max(wait.max_ms, ms);
  }

  TimerId add_timer(MonotonicClock::duration first_delay, MonotonicClock::duration period, Task task) {
    const TimerId id = next_timer++;
    auto timer = std::make_unique<Timer>(Timer{asio::steady_timer(io), period, std::move(task)});
    timer->timer.expires_after(first_delay);
    timers.emplace(id, std::move(timer));
    arm(id);
    return id;
  }

  void arm(TimerId id) {
    timers.at(id)->timer.async_wait([this, id](const std::error_code& error) {
      if (!error) {
        fire(id);
      }
    });
  }

  void fire(TimerId id) {
    const auto it = timers.find(id);
    if (it == timers.end()) {
      return;  // cancelled after it expired
    }
    Timer& t = *it->second;
    if (t.period == MonotonicClock::duration::zero()) {
      const Task task = std::move(t.task);
      timers.erase(it);
      task();
      return;
    }
    // Fixed rate: the next tick is one period after the planned one; ticks that were missed are skipped.
    auto next = t.timer.expiry() + t.period;
    const auto now = MonotonicClock::now();
    while (next <= now) {
      next += t.period;
    }
    t.timer.expires_at(next);
    const Task task = t.task;  // a copy: the task may cancel its own timer
    arm(id);
    task();
  }
};

EventLoop::EventLoop() : impl_(std::make_unique<Impl>()) {}

EventLoop::~EventLoop() = default;

void EventLoop::run() {
  // Also when a task throws: the exception leaves run(), and the loop can be run again.
  struct LeaveLoop {
    Impl& impl;
    ~LeaveLoop() {
      impl.io.restart();
      impl.loop_thread = std::thread::id();
    }
  };
  impl_->loop_thread = std::this_thread::get_id();
  const LeaveLoop leave{*impl_};
  impl_->io.run();
}

void EventLoop::stop() { impl_->io.stop(); }

void EventLoop::post(Task task) {
  asio::post(impl_->io, [impl = impl_.get(), task = std::move(task), posted_at = MonotonicClock::now()] {
    impl->record_wait(posted_at);
    task();
  });
}

EventLoop::TimerId EventLoop::call_after(std::chrono::milliseconds delay, Task task) {
  return impl_->add_timer(delay, MonotonicClock::duration::zero(), std::move(task));
}

EventLoop::TimerId EventLoop::call_every(std::chrono::milliseconds period, Task task) {
  if (period <= std::chrono::milliseconds::zero()) {
    throw std::invalid_argument("call_every needs a positive period");
  }
  return impl_->add_timer(period, period, std::move(task));
}

void EventLoop::cancel(TimerId timer) { impl_->timers.erase(timer); }

bool EventLoop::is_loop_thread() const { return impl_->loop_thread.load() == std::this_thread::get_id(); }

QueueWait EventLoop::queue_wait() const {
  const std::lock_guard<std::mutex> lock(impl_->wait_mutex);
  return impl_->wait;
}

asio::io_context& EventLoop::io_context() { return impl_->io; }

}  // namespace ondos
