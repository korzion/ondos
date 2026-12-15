// Laptop clock (IF-03), as the Python helper's Clock: the wall clock is read once, then the monotonic clock adds
// the time since then, so timestamps never jump back and keep sub-millisecond steps on Windows.
#include "ondos/clock.h"

namespace ondos {
namespace {

struct Anchor {
  double wall_s;
  MonotonicClock::time_point monotonic;
};

const Anchor& anchor() {
  static const Anchor start{
      std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count(),
      MonotonicClock::now()};
  return start;
}

}  // namespace

double now_s() {
  const Anchor& start = anchor();
  return start.wall_s + std::chrono::duration<double>(MonotonicClock::now() - start.monotonic).count();
}

double age_s(double timestamp_s, double at_s) { return at_s - timestamp_s; }

}  // namespace ondos
