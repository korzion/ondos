// CpuMeter of C · Vision: the CPU used by the Vision process, for vision/status cpu_pct (IF-04), as
// vision/cpu_meter.py.
#pragma once

#include <functional>

namespace ondos::vision {

constexpr double kMaxCpuPct = 100.0;

// The CPU time used by this process (s), summed over its threads; the operating system call is in cpu_meter.cpp.
[[nodiscard]] double process_cpu_time_s();

// CPU time used by this process since the last sample, as a share of all CPU cores (0-100 %).
class CpuMeter {
 public:
  using Clock = std::function<double()>;  // seconds

  // The default clocks are this process's CPU time and a monotonic wall clock; the tests give their own.
  explicit CpuMeter(Clock cpu_time_s = process_cpu_time_s, Clock wall_time_s = {}, unsigned int cpu_count = 0);

  double sample_pct();

 private:
  Clock cpu_time_s_;
  Clock wall_time_s_;
  double cpu_count_;
  double last_cpu_s_;
  double last_wall_s_;
};

}  // namespace ondos::vision
