#include "ondos/auto_controller/row_batches.h"

#include <algorithm>
#include <iterator>
#include <numeric>
#include <stdexcept>
#include <utility>

namespace ondos::auto_controller {

std::vector<std::vector<std::size_t>> shuffled_batches(std::size_t row_count, std::size_t batch_size,
                                                       TrainRandom& random) {
  if (batch_size == 0) {
    throw std::invalid_argument("a batch needs at least one row");
  }
  std::vector<std::size_t> rows(row_count);
  std::iota(rows.begin(), rows.end(), std::size_t{0});
  // Fisher-Yates, written here because std::shuffle gives another order with each standard library.
  for (std::size_t left = row_count; left > 1; --left) {
    std::swap(rows[left - 1], rows[random.index(left)]);
  }
  std::vector<std::vector<std::size_t>> batches;
  for (std::size_t begin = 0; begin < row_count; begin += batch_size) {
    const std::size_t end = std::min(begin + batch_size, row_count);
    batches.emplace_back(std::next(rows.begin(), static_cast<std::ptrdiff_t>(begin)),
                         std::next(rows.begin(), static_cast<std::ptrdiff_t>(end)));
  }
  return batches;
}

std::vector<float> selected_rows(const std::vector<float>& values, std::size_t numbers_per_row,
                                 const std::size_t* row_numbers, std::size_t row_count) {
  std::vector<float> selected(row_count * numbers_per_row);
  for (std::size_t i = 0; i < row_count; ++i) {
    std::copy_n(values.data() + row_numbers[i] * numbers_per_row, numbers_per_row,
                selected.data() + i * numbers_per_row);
  }
  return selected;
}

}  // namespace ondos::auto_controller
