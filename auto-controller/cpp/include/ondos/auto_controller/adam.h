// Adam: the optimizer of the training (Kingma and Ba, 2015), with the same formula as torch.optim.Adam.
#pragma once

#include <cstddef>
#include <vector>

namespace ondos::auto_controller {

// Keeps the running means of one group of parameters. A group that is not trained for some updates is simply not
// stepped; its means and its step count then stay as they are.
class Adam {
 public:
  // epsilon is added to the divisor, so it limits the step for very small gradients.
  Adam(std::size_t parameter_count, double learning_rate, double epsilon);

  // One update of the parameters against their gradient.
  void step(float* parameters, const float* gradient);

 private:
  double learning_rate_;
  double epsilon_;
  std::size_t step_count_ = 0;
  std::vector<float> means_;
  std::vector<float> mean_squares_;
};

}  // namespace ondos::auto_controller
