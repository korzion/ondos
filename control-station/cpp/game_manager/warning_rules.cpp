#include "game_manager/warning_rules.h"

#include <algorithm>
#include <cmath>

namespace ondos::control_station {
namespace {

constexpr double kStartIntensityPct = 50.0;
constexpr double kRampIntensityPct = 50.0;

}  // namespace

double warning_intensity_pct(double time_over_s, double threshold_s) {
  const double ramp = std::min(1.0, std::max(0.0, time_over_s) / threshold_s);
  return kStartIntensityPct + kRampIntensityPct * ramp;
}

double distance_mm(BoardPoint a, BoardPoint b) { return std::hypot(a.x_mm - b.x_mm, a.y_mm - b.y_mm); }

}  // namespace ondos::control_station
