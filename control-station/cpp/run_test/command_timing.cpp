#include "run_test/command_timing.h"

#include <cmath>
#include <cstdio>

#include "run_test/test_inputs.h"

namespace ondos::control_station::requirement_tests {
namespace {

std::string in_ms(double value) {
  char text[32];
  std::snprintf(text, sizeof(text), "%.1f ms", value);
  return text;
}

}  // namespace

DelayResult check_delay(double click_s, double received_s, double max_delay_ms) {
  // Rounded to the shown 0.1 ms, so the result and the text agree; + 0.0 turns -0.0 into 0.0.
  constexpr double kShownPerMs = 10.0;
  const double delay_ms = std::round((received_s - click_s) * kMsPerS * kShownPerMs) / kShownPerMs + 0.0;
  std::string note;
  if (delay_ms < -kClockDifferenceMs) {
    note = ": more than " + in_ms(kClockDifferenceMs) + " before the click, so it belongs to another click";
  } else if (delay_ms < 0.0) {
    note = ": the app's and the test's clocks differ by a few ms";
  }
  return {delay_ms >= -kClockDifferenceMs && delay_ms <= max_delay_ms, in_ms(delay_ms) + note};
}

}  // namespace ondos::control_station::requirement_tests
