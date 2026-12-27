#include "ondos/auto_controller/adam.h"

#include <cmath>

namespace ondos::auto_controller {
namespace {

constexpr double kMeanDecay = 0.9;
constexpr double kMeanSquareDecay = 0.999;

}  // namespace

Adam::Adam(std::size_t parameter_count, double learning_rate, double epsilon)
    : learning_rate_(learning_rate),
      epsilon_(epsilon),
      means_(parameter_count, 0.0F),
      mean_squares_(parameter_count, 0.0F) {}

void Adam::step(float* parameters, const float* gradient) {
  ++step_count_;
  // The means start at 0; the two corrections remove this error of the first steps.
  const auto steps = static_cast<double>(step_count_);
  const auto step_size = static_cast<float>(learning_rate_ / (1.0 - std::pow(kMeanDecay, steps)));
  const auto root_correction = static_cast<float>(1.0 / std::sqrt(1.0 - std::pow(kMeanSquareDecay, steps)));
  constexpr auto kMeanShare = static_cast<float>(1.0 - kMeanDecay);
  constexpr auto kMeanSquareShare = static_cast<float>(1.0 - kMeanSquareDecay);
  const auto epsilon = static_cast<float>(epsilon_);
  for (std::size_t i = 0; i < means_.size(); ++i) {
    means_[i] += kMeanShare * (gradient[i] - means_[i]);
    mean_squares_[i] += kMeanSquareShare * (gradient[i] * gradient[i] - mean_squares_[i]);
    parameters[i] -= step_size * means_[i] / (std::sqrt(mean_squares_[i]) * root_correction + epsilon);
  }
}

}  // namespace ondos::auto_controller
