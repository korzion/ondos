// TrainRandom: the random numbers of one TrainEnv (IF-08), from reset(seed).
//
// A seed repeats an episode. The engine is std::mt19937_64, which the C++ standard defines bit for bit; the
// conversions to a uniform, a normal value or an index are written here, because std::uniform_real_distribution and
// std::normal_distribution give different numbers with different standard libraries (gcc, MSVC). A normal value uses
// std::log, std::cos and std::sin, which may differ in the last bit between compilers, so an episode repeats exactly
// with the same build. The numbers are not the ones numpy draws for the same seed in the Python TrainEnv.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <random>

namespace ondos::auto_controller {

class TrainRandom {
 public:
  explicit TrainRandom(std::uint64_t seed);

  // Uniform in [0, 1).
  double unit();
  // Uniform in [low, high); low when the two are equal.
  double uniform(double low, double high);
  // Normal with this mean and standard deviation (Box-Muller); mean when std_dev is 0.
  double normal(double mean, double std_dev);
  // Uniform whole number in [0, count); count must be above 0.
  std::size_t index(std::size_t count);

 private:
  std::mt19937_64 engine_;
  std::optional<double> spare_normal_;  // Box-Muller gives two values; the second is used by the next call
};

}  // namespace ondos::auto_controller
