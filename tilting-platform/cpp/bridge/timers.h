// A timer that may not be set: the caller keeps the id only while the timer is waiting.
#pragma once

#include <optional>

#include "ondos/event_loop.h"

namespace ondos::bridge {

using OptionalTimer = std::optional<EventLoop::TimerId>;

inline void cancel_timer(EventLoop& loop, OptionalTimer& timer) {
  if (timer) {
    loop.cancel(*timer);
    timer.reset();
  }
}

}  // namespace ondos::bridge
