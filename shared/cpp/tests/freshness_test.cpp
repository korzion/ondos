// Freshness (IF-03): times are written out by hand, in seconds of one clock.
#include <gtest/gtest.h>

#include "ondos/freshness.h"

namespace ondos {
namespace {

TEST(Freshness, MissingUntilTheFirstMessage) {
  const Freshness input(300.0);
  EXPECT_FALSE(input.is_fresh(1000.0));
  EXPECT_FALSE(input.age_ms(1000.0).has_value());
}

TEST(Freshness, FreshUpToMaxAgeThenStale) {
  Freshness input(300.0);
  input.mark(1000.0);
  EXPECT_TRUE(input.is_fresh(1000.2));
  EXPECT_TRUE(input.is_fresh(1000.3));
  EXPECT_FALSE(input.is_fresh(1000.31));
  EXPECT_NEAR(*input.age_ms(1000.25), 250.0, 1e-6);
}

TEST(Freshness, AnOlderLateMessageDoesNotAgeTheInput) {
  Freshness input(100.0);
  input.mark(1000.0);
  input.mark(999.0);
  EXPECT_TRUE(input.is_fresh(1000.05));
}

TEST(Freshness, ForgetMakesTheInputMissing) {
  Freshness input(100.0);
  input.mark(1000.0);
  input.forget();
  EXPECT_FALSE(input.is_fresh(1000.0));
  EXPECT_DOUBLE_EQ(input.max_age_ms(), 100.0);
}

}  // namespace
}  // namespace ondos
