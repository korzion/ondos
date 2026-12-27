#include "ondos/vision/cpu_meter.h"

#include <algorithm>
#include <chrono>
#include <thread>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#else
#include <ctime>
#endif

#include "ondos/clock.h"

namespace ondos::vision {
namespace {

#ifdef _WIN32
constexpr double kFileTimeTicksPerS = 1e7;  // FILETIME counts 100 ns ticks

double seconds_of(const FILETIME& time) {
  ULARGE_INTEGER ticks;
  ticks.LowPart = time.dwLowDateTime;
  ticks.HighPart = time.dwHighDateTime;
  return static_cast<double>(ticks.QuadPart) / kFileTimeTicksPerS;
}
#else
constexpr double kNsPerS = 1e9;
#endif

double monotonic_s() {
  return std::chrono::duration<double>(MonotonicClock::now().time_since_epoch()).count();
}

// std::thread::hardware_concurrency() may give 0 when it cannot tell, as Python's os.cpu_count() may give None.
double cpu_count_or_default(unsigned int cpu_count) {
  const unsigned int count = cpu_count > 0 ? cpu_count : std::thread::hardware_concurrency();
  return static_cast<double>(std::max(1U, count));
}

}  // namespace

// Python's time.process_time(): user and system time of the whole process. std::clock() is that on Linux but the
// wall time on Windows, so each system is asked directly.
double process_cpu_time_s() {
#ifdef _WIN32
  FILETIME created;
  FILETIME exited;
  FILETIME kernel;
  FILETIME user;
  if (GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user) == 0) {
    return 0.0;
  }
  return seconds_of(kernel) + seconds_of(user);
#else
  timespec time{};
  if (clock_gettime(CLOCK_PROCESS_CPUTIME_ID, &time) != 0) {
    return 0.0;
  }
  return static_cast<double>(time.tv_sec) + static_cast<double>(time.tv_nsec) / kNsPerS;
#endif
}

CpuMeter::CpuMeter(Clock cpu_time_s, Clock wall_time_s, unsigned int cpu_count)
    : cpu_time_s_(std::move(cpu_time_s)),
      wall_time_s_(wall_time_s ? std::move(wall_time_s) : Clock(monotonic_s)),
      cpu_count_(cpu_count_or_default(cpu_count)),
      last_cpu_s_(cpu_time_s_()),
      last_wall_s_(wall_time_s_()) {}

double CpuMeter::sample_pct() {
  const double cpu_s = cpu_time_s_();
  const double wall_s = wall_time_s_();
  const double used_cpu_s = cpu_s - last_cpu_s_;
  const double elapsed_wall_s = wall_s - last_wall_s_;
  last_cpu_s_ = cpu_s;
  last_wall_s_ = wall_s;
  if (elapsed_wall_s <= 0.0) {
    return 0.0;
  }
  return std::min(kMaxCpuPct, kMaxCpuPct * used_cpu_s / (elapsed_wall_s * cpu_count_));
}

}  // namespace ondos::vision
