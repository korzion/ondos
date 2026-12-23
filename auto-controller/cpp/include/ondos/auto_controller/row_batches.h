// The rows of a training in batches, for BC and PPO.
#pragma once

#include <cstddef>
#include <vector>

#include "ondos/auto_controller/train_random.h"

namespace ondos::auto_controller {

// The numbers 0 ... row_count - 1, each once in a random order, in batches of batch_size; the last batch may be
// smaller. Throws std::invalid_argument for a batch_size of 0.
[[nodiscard]] std::vector<std::vector<std::size_t>> shuffled_batches(std::size_t row_count, std::size_t batch_size,
                                                                     TrainRandom& random);

// Copies row_count rows, the ones with these numbers, next to each other. A row has numbers_per_row numbers of values.
[[nodiscard]] std::vector<float> selected_rows(const std::vector<float>& values, std::size_t numbers_per_row,
                                               const std::size_t* row_numbers, std::size_t row_count);

}  // namespace ondos::auto_controller
