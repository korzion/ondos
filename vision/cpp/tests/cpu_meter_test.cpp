// Unit tests of CpuMeter (the Python CpuMeter had none): the share of all cores, from given clocks.
#include <gtest/gtest.h>

#include "ondos/vision/cpu_meter.h"

namespace ondos::vision {
namespace {

constexpr unsigned int kCpuCount = 4;
constexpr double kPctTolerance = 1e-9;  // the clock sums are not exact in binary (10.0 + 1.0 + 0.2)

struct Clocks {
  double cpu_s = 10.0;
  double wall_s = 100.0;
};

CpuMeter meter_on(Clocks& clocks) {
  return CpuMeter([&clocks] { return clocks.cpu_s; }, [&clocks] { return clocks.wall_s; }, kCpuCount);
}

TEST(CpuMeter, TheCpuTimeSinceTheLastSampleIsAShareOfAllCores) {
  Clocks clocks;
  CpuMeter meter = meter_on(clocks);
  clocks.cpu_s += 1.0;  // one core busy for the whole second of 4 cores
  clocks.wall_s += 1.0;
  EXPECT_NEAR(meter.sample_pct(), 25.0, kPctTolerance);
  clocks.cpu_s += 0.2;
  clocks.wall_s += 1.0;
  EXPECT_NEAR(meter.sample_pct(), 5.0, kPctTolerance);
}

TEST(CpuMeter, NoWallTimeGivesZero) {
  Clocks clocks;
  CpuMeter meter = meter_on(clocks);
  clocks.cpu_s += 1.0;
  EXPECT_EQ(meter.sample_pct(), 0.0);
}

TEST(CpuMeter, NeverAboveOneHundred) {
  Clocks clocks;
  CpuMeter meter = meter_on(clocks);
  clocks.cpu_s += 10.0;
  clocks.wall_s += 1.0;
  EXPECT_EQ(meter.sample_pct(), kMaxCpuPct);
}

TEST(CpuMeter, TheProcessCpuTimeGrowsWithWork) {
  const double before_s = process_cpu_time_s();
  volatile double sum = 0.0;
  for (int i = 0; i < 20'000'000; ++i) {
    sum = sum + 1.0;
  }
  EXPECT_GT(process_cpu_time_s(), before_s);
}

}  // namespace
}  // namespace ondos::vision
