// High-rate data from a helper thread (camera frames, PORTING.md section 4): only the newest value waits for the
// loop. A value the loop has not taken yet is replaced by a newer one and counted as dropped.
#pragma once

#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <utility>

#include "ondos/event_loop.h"

namespace ondos {

// Must live as long as the loop may still run its delivery task.
template <typename Value>
class LatestOnly {
 public:
  using Handler = std::function<void(Value)>;

  // The handler runs in the loop thread with the newest value.
  LatestOnly(EventLoop& loop, Handler handler);

  // Any thread.
  void offer(Value value);

  [[nodiscard]] std::uint64_t dropped_count() const;

 private:
  void deliver();

  EventLoop& loop_;
  Handler handler_;
  mutable std::mutex mutex_;
  std::optional<Value> pending_;
  bool delivery_posted_ = false;
  std::uint64_t dropped_count_ = 0;
};

template <typename Value>
LatestOnly<Value>::LatestOnly(EventLoop& loop, Handler handler) : loop_(loop), handler_(std::move(handler)) {}

template <typename Value>
void LatestOnly<Value>::offer(Value value) {
  bool must_post = false;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    if (pending_) {
      ++dropped_count_;
    }
    pending_ = std::move(value);
    must_post = !delivery_posted_;
    delivery_posted_ = true;
  }
  if (must_post) {
    loop_.post([this] { deliver(); });
  }
}

template <typename Value>
std::uint64_t LatestOnly<Value>::dropped_count() const {
  const std::lock_guard<std::mutex> lock(mutex_);
  return dropped_count_;
}

template <typename Value>
void LatestOnly<Value>::deliver() {
  std::optional<Value> value;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    value.swap(pending_);
    delivery_posted_ = false;
  }
  if (value) {
    handler_(std::move(*value));
  }
}

}  // namespace ondos
