// Formulas of the game/warning rules (IF-05).
#pragma once

#include "ondos/board_point.h"

namespace ondos::control_station {

// intensity_pct = 50 + 50 × min(1, time over the threshold / threshold time).
double warning_intensity_pct(double time_over_s, double threshold_s);

double distance_mm(BoardPoint a, BoardPoint b);

}  // namespace ondos::control_station
