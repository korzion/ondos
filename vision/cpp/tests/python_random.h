// Python's random.Random(seed) for the test inputs that Python made at test time from a seed (#301): the same
// numbers, so a C++ test gives the same results as the Python test it replaces.
//
// Python's generator is the Mersenne Twister (MT19937, the same as std::mt19937), but it fills the state from the seed
// with init_by_array and makes a float from two 32-bit outputs. Both are done here as Python does them.
#pragma once

#include <cstdint>
#include <random>

namespace ondos::vision::tests {

class PythonRandom {
 public:
  // random.Random(seed) for a seed of 0 .. 2^32 - 1 (Python takes the seed's 32-bit words as the key).
  explicit PythonRandom(std::uint32_t seed);

  // random.random(): a float in [0, 1) with 53 random bits.
  double random();
  // random.uniform(a, b): a + (b - a) * random().
  double uniform(double a, double b);
  // random.randrange(n) for 1 <= n <= 2^32: getrandbits(n.bit_length()) until it is below n, as Python 3.11 draws it.
  std::uint64_t randrange(std::uint64_t n);

 private:
  std::mt19937 generator_;
};

}  // namespace ondos::vision::tests
