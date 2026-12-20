// Stands in for the platform bridge in the E-stop test (E-T4).
//
// PretendPlatform publishes platform/state at a fixed rate, with the is_e_stop the test sets, so the test decides
// per case whether and when the E-stop is confirmed. A replayed confirmation can be sent next to the live messages
// with writer = replay, to check that the app does not count it.
// ASSUMPTION: E-T4 plays the platform itself instead of the fixture publisher (rule 9, recorded in #91).
#pragma once

#include <chrono>
#include <optional>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// platform/state from a valid example message, with is_e_stop changed from a test. Everything runs in the loop
// thread: call it from there (or before run()).
class PretendPlatform {
 public:
  // state_fields are the topic's own fields, without the envelope (as `msg` in fixtures/E-T4/platform_state.json).
  // The Bus checks them on the first publish and throws std::invalid_argument if they are not a valid
  // platform/state. The is_e_stop in them is ignored: the platform starts without an E-stop, as in the Python class.
  // Throws std::invalid_argument when rate_hz does not give a period of at least 1 ms (see fixtures/timer_period.h).
  PretendPlatform(EventLoop& loop, BusOptions options, Json state_fields, double rate_hz);
  ~PretendPlatform();
  // The timer holds a pointer to the object, so it must not move or be copied.
  PretendPlatform(const PretendPlatform&) = delete;
  PretendPlatform& operator=(const PretendPlatform&) = delete;
  PretendPlatform(PretendPlatform&&) = delete;
  PretendPlatform& operator=(PretendPlatform&&) = delete;

  // Starts connecting and publishes one period later, then at the fixed rate.
  void start();

  // From now on the platform (or, for writer = kReplay, a replay of it) says is_e_stop = true.
  void confirm(msg::Writer writer);

  // Both the live platform and the replay say is_e_stop = false again.
  void release();

  // Ends the timer and closes the bus. Harmless when it is not running.
  void stop();

 private:
  void publish_state();

  EventLoop& loop_;
  std::chrono::milliseconds period_ms_;
  Bus bus_;
  Json state_fields_;  // is_e_stop holds the live value
  bool is_replaying_e_stop_ = false;
  std::optional<EventLoop::TimerId> timer_;
};

}  // namespace ondos::control_station
