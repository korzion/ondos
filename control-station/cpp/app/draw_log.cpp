#include "app/draw_log.h"

#include <utility>

#include "ondos/clock.h"

namespace ondos::control_station {

DrawLog::DrawLog(TestLog log) : log_(std::move(log)) {}

void DrawLog::log_draw(const PlotDraw& draw) {
  if (!log_.is_on()) {
    return;
  }
  log_.write_line(Json{{"t_s", now_s()},
                       {"plot", draw.plot},
                       {"x_min_s", draw.x_min_s},
                       {"x_max_s", draw.x_max_s},
                       {"oldest_s", draw.oldest_s},
                       {"points", draw.points}});
}

}  // namespace ondos::control_station
