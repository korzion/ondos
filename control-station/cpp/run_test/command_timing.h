// The cs/command messages a test receives, and their time from the click that sent them.
#pragma once

#include <string>

#include "ondos/json.h"

namespace ondos::control_station::requirement_tests {

// The app and the test each read the wall clock once, at their start (clock.h), so their times can differ by a few ms,
// and what the app does right after another program can look up to this much earlier.
// ASSUMPTION: not in the design document (rule 9, recorded in #90 for E-T3 and in #334 for E-T4).
constexpr double kClockDifferenceMs = 20.0;

struct ReceivedCommand {
  double t_recv_s = 0.0;  // now_s() of the test when it arrived
  Json message;           // with the envelope
};

struct DelayResult {
  bool is_ok = false;
  std::string detail;
};

// E-R2: the command is on the bus at most max_delay_ms after the click. One that looks more than kClockDifferenceMs
// earlier belongs to another click.
DelayResult check_delay(double click_s, double received_s, double max_delay_ms);

}  // namespace ondos::control_station::requirement_tests
