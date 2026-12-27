// Stands in for GameManager in the tests in which a person uses the app (E-T3).
//
// PretendGameManager publishes game/state at a fixed rate, in the state the test sets.
// ASSUMPTION: E-T3 runs without the real GameManager, so a press changes nothing and every press can have its own
// state (rule 9, recorded in #90).
#pragma once

#include <chrono>
#include <optional>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// Everything runs in the loop thread: call it from there (or before run()).
class PretendGameManager {
 public:
  // state_fields are the topic's own fields, without the envelope (as `msg` in fixtures/E-T3/game_state.json). Throws
  // std::invalid_argument when rate_hz does not give a period of at least 1 ms (see fixtures/timer_period.h).
  PretendGameManager(EventLoop& loop, BusOptions options, Json state_fields, double rate_hz);
  ~PretendGameManager();
  // The timer holds a pointer to the object, so it must not move or be copied.
  PretendGameManager(const PretendGameManager&) = delete;
  PretendGameManager& operator=(const PretendGameManager&) = delete;
  PretendGameManager(PretendGameManager&&) = delete;
  PretendGameManager& operator=(PretendGameManager&&) = delete;

  // Starts connecting and publishes one period later, then at the fixed rate.
  void start();

  // The state from the next message on.
  void set_state(msg::State state);

 private:
  EventLoop& loop_;
  std::chrono::milliseconds period_ms_;
  Bus bus_;
  Json state_fields_;
  std::optional<EventLoop::TimerId> timer_;
};

}  // namespace ondos::control_station
