// What the PretendPlatform tests share: running the loop in virtual time and reading what reached the broker.
#pragma once

#include <chrono>
#include <vector>

#include "ondos/event_loop.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::control_station::test_support {

// Runs the loop for a virtual time (it takes no real time).
inline void run_for(EventLoop& loop, std::chrono::milliseconds duration) {
  loop.call_after(duration, [&loop] { loop.stop(); });
  loop.run();
}

// Every platform/state message the broker received, oldest first, envelope included.
inline std::vector<Json> platform_messages() {
  std::vector<Json> messages;
  for (const auto& published : fakes::published()) {
    if (published.topic == topics::kPlatformState) {
      messages.push_back(published.message);
    }
  }
  return messages;
}

}  // namespace ondos::control_station::test_support
