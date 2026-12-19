// PythonRandom gives the numbers of Python's random.Random(seed) (#301). The expected values were printed by Python
// 3 (repr of random.Random(seed).random() and .uniform()), the same for every Python 3 version.
#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

#include "python_random.h"

namespace ondos::vision::tests {
namespace {

struct Expected {
  std::uint32_t seed;
  std::vector<double> randoms;  // the first three random()
  double uniform_step;          // then uniform(-0.5, 0.5)
  double uniform_age;           // then uniform(12, 30)
};

TEST(PythonRandom, GivesTheNumbersOfPython) {
  const std::vector<Expected> expected{
      {0, {0.8444218515250481, 0.7579544029403025, 0.420571580830845}, -0.24108324970703665, 21.202944984634954},
      {1, {0.13436424411240122, 0.8474337369372327, 0.763774618976614}, -0.2449309742605783, 20.917831567654936},
      {54, {0.9136429725548911, 0.13747801958723116, 0.5560701362634135}, -0.016977512167117847, 29.261647468623554},
      {4294967295U, {0.6353574441341173, 0.20319993954407756, 0.6073666030347188}, -0.20866447237841224,
       18.12050069353638},
  };
  for (const Expected& e : expected) {
    PythonRandom random(e.seed);
    for (const double value : e.randoms) {
      EXPECT_EQ(random.random(), value) << e.seed;
    }
    EXPECT_EQ(random.uniform(-0.5, 0.5), e.uniform_step) << e.seed;
    EXPECT_EQ(random.uniform(12.0, 30.0), e.uniform_age) << e.seed;
  }
}

TEST(PythonRandom, StaysWithPythonPastTheFirstStateRefill) {
  // 2000 numbers use 4000 outputs, more than the 624 words of one state.
  PythonRandom random(54);
  for (int i = 0; i < 2000; ++i) {
    (void)random.random();
  }
  EXPECT_EQ(random.random(), 0.28307954395605683);
}

}  // namespace
}  // namespace ondos::vision::tests
