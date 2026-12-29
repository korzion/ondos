// Makes the timers of this program exact to about 1 ms while it exists (E-R6, E-T14). By default Windows wakes a
// program only every 15.6 ms, so some 16 ms frames came one step late. Does nothing on Linux: timers are exact there.
#pragma once

namespace ondos::control_station {

class FineTimer {
 public:
  FineTimer();
  ~FineTimer();
  FineTimer(const FineTimer&) = delete;
  FineTimer& operator=(const FineTimer&) = delete;
  FineTimer(FineTimer&&) = delete;
  FineTimer& operator=(FineTimer&&) = delete;

 private:
  [[maybe_unused]] bool is_active_ = false;  // used on Windows only
};

}  // namespace ondos::control_station
