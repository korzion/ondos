// Fakes of the shared/cpp runtime (#256), for part issues that start before the real bodies (#267).
//
// Link ondos::shared_fakes instead of the runtime library. It has the same symbols, so module code does not change
// when the real bodies arrive:
// - EventLoop: one thread, virtual time. When the loop has nothing to run it jumps the clock to the next timer, so
//   a test of a 10 s timeout takes no real time. It does so also while a helper thread is still working: its
//   result, posted later, arrives after the timeouts have fired. Test such parts (camera frames, LatestOnly) with
//   the real runtime, or finish the helper's work before the loop runs. io_context() exists but is never run: no
//   SerialPort on the fakes.
// - now_s(): the virtual clock below, not the laptop clock.
// - Bus: an in-process broker shared by every Bus of the process; no Mosquitto. It follows bus.h: envelope, the
//   checks of check_message, retained messages, latest(), sys/online/<program>, replay and repeat drops, retained
//   cs/variables ignored, and the proposed drop-while-disconnected.
// The functions here steer the fakes from a test; they exist only in ondos::shared_fakes.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/bus.h"
#include "ondos/json.h"

namespace ondos::fakes {

// ---- virtual clock (now_s)
inline constexpr double kStartTimeS = 1797256800.0;  // 2026-12-14 14:00 UTC; any fixed Unix time would do

void set_now_s(double now_s);
void advance_s(double seconds);

// ---- broker
struct PublishedMessage {
  std::string topic;
  Json message;  // the bool for sys/online/<program>; empty for JPEGs
  bool is_retained = false;
};

// Clears retained messages and the publish log, sets the broker up and the clock to kStartTimeS. Call between
// tests; Bus objects of the previous test must be gone.
void reset();

// Broker down: every Bus is disconnected and publish drops (bus.h). Broker up: every Bus that was connected
// connects again (sys/online/<program> = true, retained messages delivered again).
void set_broker_up(bool is_up);

// The program dies without close(): the broker publishes its Last Will, sys/online/<program> = false.
void crash(Bus& bus);

// Everything the broker received, oldest first.
std::vector<PublishedMessage> published();

// The retained message of a topic, if any.
std::optional<Json> retained(std::string_view topic);

}  // namespace ondos::fakes
