#pragma once
#include <cstdint>

namespace ondos {

// Fires every period_us without drift: the next due time moves by one period, not to "now".
// If the caller is late by more than max_lag_us, the timer restarts from now instead of firing in a burst.
// All times are uint32 microseconds that wrap (micros()); differences are taken modulo 2^32.
class PeriodicTimer {
 public:
  PeriodicTimer(uint32_t period_us, uint32_t max_lag_us) : period_us_(period_us), max_lag_us_(max_lag_us) {}

  // True when a period has passed; call it once per loop().
  bool due(uint32_t now_us) {
    if (!has_started_) {
      has_started_ = true;
      next_us_ = now_us + period_us_;
      return true;
    }
    const uint32_t late_us = now_us - next_us_;
    if (late_us >= HALF_RANGE_US) {  // next_us_ is still in the future
      return false;
    }
    next_us_ = (late_us >= max_lag_us_) ? now_us + period_us_ : next_us_ + period_us_;
    return true;
  }

 private:
  static constexpr uint32_t HALF_RANGE_US = 0x80000000u;

  uint32_t period_us_;
  uint32_t max_lag_us_;
  uint32_t next_us_ = 0;
  bool has_started_ = false;
};

}  // namespace ondos
