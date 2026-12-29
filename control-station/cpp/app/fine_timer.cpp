#include "app/fine_timer.h"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
// after windows.h, which it needs
#include <timeapi.h>
#endif

#include <iostream>

namespace ondos::control_station {

#ifdef _WIN32

namespace {
constexpr UINT kTimerStepMs = 1;
}  // namespace

FineTimer::FineTimer() : is_active_(timeBeginPeriod(kTimerStepMs) == TIMERR_NOERROR) {
  if (!is_active_) {
    std::cerr << "cs_app: Windows refused the 1 ms timer step, some frames can come late" << std::endl;
  }
}

FineTimer::~FineTimer() {
  if (is_active_) {
    timeEndPeriod(kTimerStepMs);
  }
}

#else

FineTimer::FineTimer() = default;
FineTimer::~FineTimer() = default;

#endif

}  // namespace ondos::control_station
