// Behaviour cloning, the calculation: the policy network learns to give the action of each row for its observation.
// BCTrainer (D.5) collects the rows and saves the model.
#pragma once

#include <cstddef>
#include <vector>

#include "ondos/auto_controller/mlp.h"
#include "ondos/auto_controller/train_random.h"

namespace ondos::auto_controller {

// STARTING VALUES, to be tuned with the trained models.
struct BcSettings {
  std::size_t epochs = 30;
  std::size_t batch_size = 256;
  double learning_rate = 1e-3;
};

// The rows in the order they were recorded.
struct DemonstrationRows {
  std::vector<float> inputs;  // kNetworkInputCount numbers per row
  std::vector<float> actions;  // kActionCount numbers per row, -1...1

  [[nodiscard]] std::size_t size() const;
};

struct BcResult {
  std::size_t validation_row_count = 0;
  double validation_loss = 0.0;  // mean squared error of the action, on rows the network was not trained with
};

// Trains policy on all rows but the last tenth and measures the error on that tenth. Throws std::invalid_argument for
// fewer than two rows.
BcResult clone_behaviour(Mlp& policy, const DemonstrationRows& rows, const BcSettings& settings, TrainRandom& random);

}  // namespace ondos::auto_controller
