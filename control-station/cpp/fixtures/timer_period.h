// The timer period of a stand-in that publishes at a fixed rate (PretendPlatform, GameWorld).
#pragma once

#include <chrono>
#include <string_view>

namespace ondos::control_station {

// The loop's timers count whole milliseconds, so the period is rounded to them: 50 Hz gives 20 ms exactly, and a
// rate that does not divide 1000 runs at the nearest one (30 Hz at 33 ms). Throws std::invalid_argument for a rate
// with no period of at least 1 ms: a bug in the caller.
// stand_in names the caller in the error, so a test that builds two stand-ins tells which one refused its rate.
std::chrono::milliseconds period_from_rate(double rate_hz, std::string_view stand_in);

}  // namespace ondos::control_station
