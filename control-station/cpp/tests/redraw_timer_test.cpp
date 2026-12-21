// RedrawTimer keeps the mean rate of a panel (E.7) although it is asked only once per frame.
#include "app/redraw_timer.h"

#include <gtest/gtest.h>

namespace ondos::control_station {
namespace {

constexpr double kStartS = 1000.0;
constexpr double kRateHz = 20.0;
constexpr double kFrameS = 0.016;  // the frame period of cs_app

// How often the timer is due in frames from start_s on.
int count_renewals(RedrawTimer& timer, double start_s, double duration_s) {
  int renewals = 0;
  const int frames = static_cast<int>(duration_s / kFrameS);
  for (int frame = 0; frame < frames; ++frame) {
    renewals += timer.is_due(start_s + frame * kFrameS) ? 1 : 0;
  }
  return renewals;
}

TEST(RedrawTimer, KeepsTheMeanRateAtTheFrameRateOfTheApp) {
  RedrawTimer timer(kRateHz);
  EXPECT_NEAR(count_renewals(timer, kStartS, 10.0), 200, 1);
}

TEST(RedrawTimer, IsDueAtTheFirstCallAndNotAgainAtOnce) {
  RedrawTimer timer(kRateHz);
  EXPECT_TRUE(timer.is_due(kStartS));
  EXPECT_FALSE(timer.is_due(kStartS));
}

TEST(RedrawTimer, DoesNotCatchUpAfterAPause) {
  RedrawTimer timer(kRateHz);
  timer.is_due(kStartS);
  EXPECT_TRUE(timer.is_due(kStartS + 60.0));  // the panel was closed for a minute
  EXPECT_FALSE(timer.is_due(kStartS + 60.0 + kFrameS));
}

TEST(RedrawTimer, RenewNowIsDueAtOnce) {
  RedrawTimer timer(kRateHz);
  timer.is_due(kStartS);
  timer.renew_now();
  EXPECT_TRUE(timer.is_due(kStartS + kFrameS));
}

TEST(RedrawTimer, GoesOnAfterTheClockWasSetBack) {
  RedrawTimer timer(kRateHz);
  timer.is_due(kStartS);
  EXPECT_TRUE(timer.is_due(kStartS - 3600.0));
  EXPECT_NEAR(count_renewals(timer, kStartS - 3600.0 + kFrameS, 10.0), 200, 1);
}

}  // namespace
}  // namespace ondos::control_station
