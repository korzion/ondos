// When a panel renews what it shows. ImGui draws every panel in every frame, so a panel with its own rate (E.7
// maze_view_rate_hz, plot_rate_hz) keeps its picture between two renewals.
#pragma once

namespace ondos::control_station {

class RedrawTimer {
 public:
  explicit RedrawTimer(double rate_hz) : period_s_(1.0 / rate_hz) {}

  // True when the next renewal is due. The due times stay on a fixed grid: counted from the last renewal instead,
  // every wait would be rounded up to the next frame, and 20 Hz would become about 16 Hz at 60 frames per second.
  bool is_due(double now_s) {
    const bool is_clock_set_back = next_due_s_ - now_s > period_s_;
    if (now_s < next_due_s_ && !is_clock_set_back) {
      return false;
    }
    const double next_on_grid_s = next_due_s_ + period_s_;
    const bool is_on_time = next_on_grid_s > now_s && !is_clock_set_back;
    next_due_s_ = is_on_time ? next_on_grid_s : now_s + period_s_;  // after a pause a new grid starts
    return true;
  }

  // The next call of is_due() is true.
  void renew_now() { next_due_s_ = 0.0; }

 private:
  double period_s_;
  double next_due_s_ = 0.0;
};

}  // namespace ondos::control_station
