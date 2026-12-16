// The real laptop clock (#267): Unix time, never steps back.
#include <gtest/gtest.h>

#include <chrono>

#include "ondos/clock.h"

namespace ondos {
namespace {

TEST(RuntimeClock, IsUnixTimeNearTheSystemClock) {
  const double system_s =
      std::chrono::duration<double>(std::chrono::system_clock::now().time_since_epoch()).count();
  EXPECT_NEAR(now_s(), system_s, 1.0);
}

TEST(RuntimeClock, NeverStepsBack) {
  double previous = now_s();
  for (int i = 0; i < 10000; ++i) {
    const double t = now_s();
    ASSERT_GE(t, previous);
    previous = t;
  }
}

TEST(RuntimeClock, AgeIsTheDifference) { EXPECT_DOUBLE_EQ(age_s(100.0, 100.25), 0.25); }

}  // namespace
}  // namespace ondos
