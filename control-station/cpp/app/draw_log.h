// Draw log of the plots (test E-T1), on when ONDOS_DRAW_LOG names a file. The lines are those of the TypeScript app
// (control-station/src/common/drawLog.ts): one for every renewal of a chart that was really drawn.
#pragma once

#include <cstddef>
#include <string_view>

#include "app/test_log.h"

namespace ondos::control_station {

inline constexpr char kDrawLogEnvironment[] = "ONDOS_DRAW_LOG";

struct PlotDraw {
  std::string_view plot;  // the title of the chart, e.g. "vision/ball (mm/s)"
  double x_min_s = 0.0;   // left edge of the time axis as ImPlot shows it
  double x_max_s = 0.0;
  double oldest_s = 0.0;  // time of the oldest sample still stored
  std::size_t points = 0;
};

class DrawLog {
 public:
  explicit DrawLog(TestLog log);

  void log_draw(const PlotDraw& draw);

 private:
  TestLog log_;
};

}  // namespace ondos::control_station
