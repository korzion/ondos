#include "ondos/auto_controller/mlp.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>
#include <utility>

namespace ondos::auto_controller {
namespace {

constexpr std::size_t kLanes = 8;  // sums that run side by side, so the compiler can use vector instructions

float dot(const float* a, const float* b, std::size_t count) {
  std::array<float, kLanes> sums{};
  std::size_t i = 0;
  for (; i + kLanes <= count; i += kLanes) {
    for (std::size_t lane = 0; lane < kLanes; ++lane) {
      sums[lane] += a[i + lane] * b[i + lane];
    }
  }
  float total = 0.0F;
  for (const float sum : sums) {
    total += sum;
  }
  for (; i < count; ++i) {
    total += a[i] * b[i];
  }
  return total;
}

void add_scaled(const float* values, float scale, std::size_t count, float* sums) {
  for (std::size_t i = 0; i < count; ++i) {
    sums[i] += scale * values[i];
  }
}

using Vector = std::vector<double>;

double dot(const Vector& a, const Vector& b) {
  double total = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) {
    total += a[i] * b[i];
  }
  return total;
}

// count random vectors of length 1 that are at right angles to each other (Gram-Schmidt); count <= length.
std::vector<Vector> orthogonal_vectors(std::size_t count, std::size_t length, TrainRandom& random) {
  std::vector<Vector> vectors;
  while (vectors.size() < count) {
    Vector vector(length);
    for (double& value : vector) {
      value = random.normal(0.0, 1.0);
    }
    for (const Vector& other : vectors) {
      const double overlap = dot(vector, other);
      for (std::size_t i = 0; i < length; ++i) {
        vector[i] -= overlap * other[i];
      }
    }
    const double norm = std::sqrt(dot(vector, vector));
    for (double& value : vector) {
      value /= norm;
    }
    vectors.push_back(std::move(vector));
  }
  return vectors;
}

}  // namespace

Mlp::Mlp(const std::vector<std::size_t>& layer_sizes) {
  if (layer_sizes.size() < 2 || std::count(layer_sizes.begin(), layer_sizes.end(), std::size_t{0}) > 0) {
    throw std::invalid_argument("a network needs the size of its inputs and of its outputs, and no size can be 0");
  }
  std::size_t offset = 0;
  for (std::size_t i = 0; i + 1 < layer_sizes.size(); ++i) {
    Layer layer;
    layer.input_count = layer_sizes[i];
    layer.output_count = layer_sizes[i + 1];
    layer.weights_offset = offset;
    layer.biases_offset = offset + layer.input_count * layer.output_count;
    offset = layer.biases_offset + layer.output_count;
    layers_.push_back(layer);
  }
  parameters_.assign(offset, 0.0F);
}

void Mlp::initialize(TrainRandom& random, double hidden_gain, double output_gain) {
  std::fill(parameters_.begin(), parameters_.end(), 0.0F);
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    initialize_layer(layers_[i], random, i + 1 == layers_.size() ? output_gain : hidden_gain);
  }
}

void Mlp::initialize_layer(const Layer& layer, TrainRandom& random, double gain) {
  const bool has_more_outputs = layer.output_count > layer.input_count;
  const std::size_t count = std::min(layer.input_count, layer.output_count);
  const std::size_t length = std::max(layer.input_count, layer.output_count);
  const std::vector<Vector> vectors = orthogonal_vectors(count, length, random);
  for (std::size_t output = 0; output < layer.output_count; ++output) {
    for (std::size_t input = 0; input < layer.input_count; ++input) {
      const double value = has_more_outputs ? vectors[input][output] : vectors[output][input];
      parameters_[layer.weight_index(output, input)] = static_cast<float>(gain * value);
    }
  }
}

void Mlp::forward(const float* inputs, std::size_t row_count, Pass& pass) const {
  pass.row_count = row_count;
  pass.layer_values.resize(layers_.size() + 1);
  pass.layer_values.front().assign(inputs, inputs + row_count * layers_.front().input_count);
  for (std::size_t i = 0; i < layers_.size(); ++i) {
    const Layer& layer = layers_[i];
    const float* weights = parameters_.data() + layer.weights_offset;
    const float* biases = parameters_.data() + layer.biases_offset;
    const std::vector<float>& layer_inputs = pass.layer_values[i];
    std::vector<float>& outputs = pass.layer_values[i + 1];
    outputs.resize(row_count * layer.output_count);
    for (std::size_t row = 0; row < row_count; ++row) {
      const float* row_inputs = layer_inputs.data() + row * layer.input_count;
      float* row_outputs = outputs.data() + row * layer.output_count;
      std::copy(biases, biases + layer.output_count, row_outputs);
      for (std::size_t input = 0; input < layer.input_count; ++input) {
        add_scaled(weights + input * layer.output_count, row_inputs[input], layer.output_count, row_outputs);
      }
    }
    if (i + 1 < layers_.size()) {
      std::transform(outputs.begin(), outputs.end(), outputs.begin(), [](float value) { return std::tanh(value); });
    }
  }
}

void Mlp::add_gradient(const Pass& pass, std::vector<float> output_gradient, std::vector<float>& gradient) const {
  std::vector<float> input_gradient;
  for (std::size_t i = layers_.size(); i-- > 0;) {
    const Layer& layer = layers_[i];
    const float* weights = parameters_.data() + layer.weights_offset;
    const std::vector<float>& layer_inputs = pass.layer_values[i];
    input_gradient.assign(i > 0 ? layer_inputs.size() : 0, 0.0F);
    for (std::size_t row = 0; row < pass.row_count; ++row) {
      const float* row_inputs = layer_inputs.data() + row * layer.input_count;
      const float* row_gradient = output_gradient.data() + row * layer.output_count;
      add_scaled(row_gradient, 1.0F, layer.output_count, gradient.data() + layer.biases_offset);
      for (std::size_t input = 0; input < layer.input_count; ++input) {
        add_scaled(row_gradient, row_inputs[input], layer.output_count,
                   gradient.data() + layer.weight_index(0, input));
        if (i > 0) {
          // The input is the tanh of the layer before; its derivative is 1 - tanh².
          const float tanh_slope = 1.0F - row_inputs[input] * row_inputs[input];
          input_gradient[row * layer.input_count + input] =
              tanh_slope * dot(weights + input * layer.output_count, row_gradient, layer.output_count);
        }
      }
    }
    output_gradient.swap(input_gradient);
  }
}

}  // namespace ondos::auto_controller
