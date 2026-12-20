#include "fixtures/timer_period.h"

#include <chrono>
#include <cmath>
#include <stdexcept>
#include <string>
#include <string_view>

namespace ondos::control_station {
namespace {

constexpr double kMsPerSecond = 1000.0;

}  // namespace

std::chrono::milliseconds period_from_rate(double rate_hz, std::string_view stand_in) {
  // The negated comparison also rejects NaN.
  const double period_ms = !(rate_hz > 0.0) ? 0.0 : std::round(kMsPerSecond / rate_hz);
  if (period_ms < 1.0) {
    throw std::invalid_argument(std::string(stand_in) + " needs a rate that gives a period of at least 1 ms, got " +
                                std::to_string(rate_hz) + " Hz");
  }
  return std::chrono::milliseconds(static_cast<long long>(period_ms));
}

}  // namespace ondos::control_station
