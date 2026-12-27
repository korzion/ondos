// Mlp: the small fully connected network of the models, with what training needs: the values of a batch of rows and the
// gradient of a loss. Hidden layers use tanh, the output layer is linear. The AIController has its own, simpler code
// for one observation at runtime; this class is only used for training.
//
// The numbers are float, as in the weight file (<model_version>.weights.json).
#pragma once

#include <cstddef>
#include <vector>

#include "ondos/auto_controller/train_random.h"

namespace ondos::auto_controller {

class Mlp {
 public:
  // One layer: values · weights + biases. The offsets are positions in parameters(); the weight from input i to output
  // o is at weights_offset + i * output_count + o, so that the inner loops run over neighbouring numbers.
  struct Layer {
    std::size_t input_count = 0;
    std::size_t output_count = 0;
    std::size_t weights_offset = 0;
    std::size_t biases_offset = 0;

    [[nodiscard]] std::size_t weight_index(std::size_t output, std::size_t input) const {
      return weights_offset + input * output_count + output;
    }
  };

  // The values of every layer for a batch, row after row: first the inputs, last the outputs of the network.
  struct Pass {
    std::size_t row_count = 0;
    std::vector<std::vector<float>> layer_values;

    [[nodiscard]] const std::vector<float>& outputs() const { return layer_values.back(); }
  };

  // layer_sizes: the inputs, the hidden layers and the outputs. All parameters are 0. Throws std::invalid_argument for
  // fewer than two sizes or a size of 0.
  explicit Mlp(const std::vector<std::size_t>& layer_sizes);

  // The usual start of PPO: zero biases and random orthogonal weights, multiplied by hidden_gain and, for the last
  // layer, by output_gain.
  void initialize(TrainRandom& random, double hidden_gain, double output_gain);

  // Computes row_count rows of inputs. pass can be used again, which saves the memory allocations.
  void forward(const float* inputs, std::size_t row_count, Pass& pass) const;

  // Adds the gradient of a loss to gradient (same order as parameters()). output_gradient is the gradient of the loss
  // by the outputs of pass, row after row.
  void add_gradient(const Pass& pass, std::vector<float> output_gradient, std::vector<float>& gradient) const;

  [[nodiscard]] const std::vector<Layer>& layers() const { return layers_; }
  [[nodiscard]] const std::vector<float>& parameters() const { return parameters_; }
  [[nodiscard]] std::vector<float>& parameters() { return parameters_; }

 private:
  void initialize_layer(const Layer& layer, TrainRandom& random, double gain);

  std::vector<Layer> layers_;
  std::vector<float> parameters_;
};

}  // namespace ondos::auto_controller
