#include "ondos/auto_controller/train_random.h"

#include <cmath>
#include <limits>
#include <stdexcept>

namespace ondos::auto_controller {
namespace {

constexpr int kUnusedBits = 64 - std::numeric_limits<double>::digits;  // a double holds 53 random bits
constexpr double kUnitStep = 1.0 / static_cast<double>(std::uint64_t{1} << std::numeric_limits<double>::digits);
constexpr double kTwoPi = 6.283185307179586476925286766559;

}  // namespace

TrainRandom::TrainRandom(std::uint64_t seed) : engine_(seed) {}

double TrainRandom::unit() {
  return static_cast<double>(engine_() >> kUnusedBits) * kUnitStep;
}

double TrainRandom::uniform(double low, double high) {
  return low + (high - low) * unit();
}

double TrainRandom::normal(double mean, double std_dev) {
  double standard = 0.0;
  if (spare_normal_) {
    standard = *spare_normal_;
    spare_normal_.reset();
  } else {
    const double radius = std::sqrt(-2.0 * std::log(1.0 - unit()));  // 1 - unit() is in (0, 1], so log is finite
    const double angle = kTwoPi * unit();
    standard = radius * std::cos(angle);
    spare_normal_ = radius * std::sin(angle);
  }
  return mean + std_dev * standard;
}

std::size_t TrainRandom::index(std::size_t count) {
  if (count == 0) {
    throw std::invalid_argument("TrainRandom::index needs a count above 0");
  }
  // Values at or above the last whole multiple of count are drawn again, so every index is equally likely.
  const std::uint64_t range = static_cast<std::uint64_t>(count);
  const std::uint64_t limit = std::numeric_limits<std::uint64_t>::max() - std::numeric_limits<std::uint64_t>::max() % range;
  std::uint64_t value = engine_();
  while (value >= limit) {
    value = engine_();
  }
  return static_cast<std::size_t>(value % range);
}

}  // namespace ondos::auto_controller
