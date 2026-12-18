// Virtual clock of the fakes: now_s() returns a time the test and the fake EventLoop set.
#include <atomic>

#include "ondos/clock.h"
#include "ondos/fakes/fakes.h"

namespace ondos {
namespace {

std::atomic<double>& virtual_now_s() {
  static std::atomic<double> now{fakes::kStartTimeS};
  return now;
}

}  // namespace

double now_s() { return virtual_now_s().load(); }

double age_s(double timestamp_s, double at_s) { return at_s - timestamp_s; }

namespace fakes {

void set_now_s(double now_s) { virtual_now_s().store(now_s); }

void advance_s(double seconds) {
  auto& now = virtual_now_s();
  double current = now.load();
  while (!now.compare_exchange_weak(current, current + seconds)) {
  }
}

}  // namespace fakes
}  // namespace ondos
