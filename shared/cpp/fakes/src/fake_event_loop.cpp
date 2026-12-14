// Fake EventLoop: one thread, virtual time (see fakes.h).
#include <algorithm>
#include <asio/io_context.hpp>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <stdexcept>
#include <thread>
#include <utility>

#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"

namespace ondos {

struct EventLoop::Impl {
  struct Posted {
    Task task;
    MonotonicClock::time_point posted_at;
  };
  struct Timer {
    double due_s = 0.0;
    double period_s = 0.0;  // 0 for call_after
    Task task;
  };

  // Guarded by mutex: what other threads touch.
  std::mutex mutex;
  std::condition_variable wake;
  std::deque<Posted> tasks;
  bool is_stop_requested = false;
  std::thread::id loop_thread;
  QueueWait wait;

  // Loop thread only.
  std::map<TimerId, Timer> timers;
  TimerId next_timer = 1;

  asio::io_context io;

  void record_wait(MonotonicClock::time_point posted_at) {
    const double ms = std::chrono::duration<double, std::milli>(MonotonicClock::now() - posted_at).count();
    ++wait.task_count;
    wait.last_ms = ms;
    wait.mean_ms += (ms - wait.mean_ms) / static_cast<double>(wait.task_count);
    wait.max_ms = std::max(wait.max_ms, ms);
  }

  // Runs the earliest timer, jumping the virtual clock to it when it lies ahead; false when there is none.
  bool run_next_timer() {
    auto next = timers.end();
    for (auto it = timers.begin(); it != timers.end(); ++it) {
      if (next == timers.end() || it->second.due_s < next->second.due_s) {
        next = it;
      }
    }
    if (next == timers.end()) {
      return false;
    }
    if (next->second.due_s > now_s()) {
      fakes::set_now_s(next->second.due_s);
    }
    Task task = next->second.task;  // a copy: the task may cancel its own timer
    if (next->second.period_s > 0.0) {
      double due = next->second.due_s + next->second.period_s;
      while (due <= now_s()) {  // skip ticks that were missed
        due += next->second.period_s;
      }
      next->second.due_s = due;
    } else {
      timers.erase(next);
    }
    task();
    return true;
  }
};

EventLoop::EventLoop() : impl_(std::make_unique<Impl>()) {}

EventLoop::~EventLoop() = default;

void EventLoop::run() {
  {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->loop_thread = std::this_thread::get_id();
  }
  while (true) {
    std::unique_lock<std::mutex> lock(impl_->mutex);
    if (impl_->is_stop_requested) {
      impl_->is_stop_requested = false;
      break;
    }
    if (!impl_->tasks.empty()) {
      Impl::Posted posted = std::move(impl_->tasks.front());
      impl_->tasks.pop_front();
      impl_->record_wait(posted.posted_at);
      lock.unlock();
      posted.task();
      continue;
    }
    lock.unlock();
    if (impl_->run_next_timer()) {
      continue;
    }
    lock.lock();
    impl_->wake.wait(lock, [this] { return impl_->is_stop_requested || !impl_->tasks.empty(); });
  }
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  impl_->loop_thread = std::thread::id();
}

void EventLoop::stop() {
  {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->is_stop_requested = true;
  }
  impl_->wake.notify_all();
}

void EventLoop::post(Task task) {
  {
    const std::lock_guard<std::mutex> lock(impl_->mutex);
    impl_->tasks.push_back({std::move(task), MonotonicClock::now()});
  }
  impl_->wake.notify_all();
}

EventLoop::TimerId EventLoop::call_after(std::chrono::milliseconds delay, Task task) {
  const TimerId id = impl_->next_timer++;
  impl_->timers[id] = {now_s() + static_cast<double>(delay.count()) / 1000.0, 0.0, std::move(task)};
  return id;
}

EventLoop::TimerId EventLoop::call_every(std::chrono::milliseconds period, Task task) {
  if (period <= std::chrono::milliseconds::zero()) {
    throw std::invalid_argument("call_every needs a positive period");
  }
  const double period_s = static_cast<double>(period.count()) / 1000.0;
  const TimerId id = impl_->next_timer++;
  impl_->timers[id] = {now_s() + period_s, period_s, std::move(task)};
  return id;
}

void EventLoop::cancel(TimerId timer) { impl_->timers.erase(timer); }

bool EventLoop::is_loop_thread() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->loop_thread == std::this_thread::get_id();
}

QueueWait EventLoop::queue_wait() const {
  const std::lock_guard<std::mutex> lock(impl_->mutex);
  return impl_->wait;
}

asio::io_context& EventLoop::io_context() { return impl_->io; }

}  // namespace ondos
