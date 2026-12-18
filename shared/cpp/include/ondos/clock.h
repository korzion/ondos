// Laptop clock (IF-03): every program stamps timestamp_s with it.
#pragma once

#include <chrono>

namespace ondos {

// Unix time in seconds. The wall clock is read once at start-up and a monotonic clock adds the time since then,
// because the wall clock is too coarse on Windows. The envelope timestamp_s, the Bus's t_recv_s and every
// freshness check use this clock.
double now_s();

// Age of a message at time at_s, from its envelope timestamp_s (IF-03).
double age_s(double timestamp_s, double at_s);

// Monotonic clock for timers and durations inside one program; never sent on the bus.
using MonotonicClock = std::chrono::steady_clock;

}  // namespace ondos
