#include "python_random.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <stdexcept>

namespace ondos::vision::tests {
namespace {

constexpr std::size_t kStateSize = std::mt19937::state_size;  // 624 words

// The state that init_by_array of Python's _randommodule.c (the MT19937 reference code) makes from the key, handed to
// std::mt19937 as a seed sequence: seed() takes the words as they are.
class InitByArray {
 public:
  using result_type = std::uint32_t;

  explicit InitByArray(std::uint32_t key) {
    constexpr std::uint32_t kInitGenrandSeed = 19650218U;
    constexpr std::uint32_t kGenrandMultiplier = 1812433253U;
    constexpr std::uint32_t kFirstMixMultiplier = 1664525U;
    constexpr std::uint32_t kSecondMixMultiplier = 1566083941U;
    constexpr std::uint32_t kTopBit = 0x80000000U;
    constexpr int kShift = 30;
    state_[0] = kInitGenrandSeed;
    for (std::size_t i = 1; i < kStateSize; ++i) {
      state_[i] = kGenrandMultiplier * (state_[i - 1] ^ (state_[i - 1] >> kShift)) + static_cast<std::uint32_t>(i);
    }
    std::size_t i = 1;
    for (std::size_t k = kStateSize; k > 0; --k) {  // one key word, so j is always 0
      state_[i] = (state_[i] ^ ((state_[i - 1] ^ (state_[i - 1] >> kShift)) * kFirstMixMultiplier)) + key;
      if (++i >= kStateSize) {
        state_[0] = state_[kStateSize - 1];
        i = 1;
      }
    }
    for (std::size_t k = kStateSize - 1; k > 0; --k) {
      state_[i] = (state_[i] ^ ((state_[i - 1] ^ (state_[i - 1] >> kShift)) * kSecondMixMultiplier)) -
                  static_cast<std::uint32_t>(i);
      if (++i >= kStateSize) {
        state_[0] = state_[kStateSize - 1];
        i = 1;
      }
    }
    state_[0] = kTopBit;  // the state is never all zero
  }

  template <typename Iterator>
  void generate(Iterator begin, Iterator end) const {
    for (std::size_t i = 0; begin != end && i < kStateSize; ++begin, ++i) {
      *begin = state_[i];
    }
  }

 private:
  std::array<std::uint32_t, kStateSize> state_{};
};

}  // namespace

PythonRandom::PythonRandom(std::uint32_t seed) {
  InitByArray state(seed);
  generator_.seed(state);
}

double PythonRandom::random() {
  // genrand_res53: 27 bits of one output and 26 bits of the next.
  constexpr int kHighShift = 5;
  constexpr int kLowShift = 6;
  constexpr double kLowScale = 67108864.0;           // 2^26
  constexpr double kResolution = 1.0 / 9007199254740992.0;  // 2^-53
  const std::uint32_t high = static_cast<std::uint32_t>(generator_()) >> kHighShift;
  const std::uint32_t low = static_cast<std::uint32_t>(generator_()) >> kLowShift;
  return (high * kLowScale + low) * kResolution;
}

double PythonRandom::uniform(double a, double b) { return a + (b - a) * random(); }

std::uint64_t PythonRandom::randrange(std::uint64_t n) {
  constexpr std::uint64_t kMaxN = std::uint64_t{1} << 32;  // getrandbits of one 32-bit output
  constexpr int kOutputBits = 32;
  if (n < 1 || n > kMaxN) {
    throw std::invalid_argument("PythonRandom::randrange: n must be 1 .. 2^32");
  }
  int bit_length = 0;
  for (std::uint64_t rest = n; rest > 0; rest >>= 1) {
    ++bit_length;
  }
  const int shift = kOutputBits - std::min(bit_length, kOutputBits);
  // getrandbits(k) for k <= 32 is one output shifted right by 32 - k; n = 2^32 has 33 bits but every output is below it.
  std::uint64_t value = static_cast<std::uint32_t>(generator_()) >> shift;
  while (value >= n) {
    value = static_cast<std::uint32_t>(generator_()) >> shift;
  }
  return value;
}

}  // namespace ondos::vision::tests
