// Route (C.5): the answer of the route function for one ball position, with the fields of plan/route (IF-04).
#pragma once

#include <optional>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/messages.h"

namespace ondos {

using RouteStatus = msg::RouteStatus;  // valid, no_path, invalid (generated from common.schema.json)

// maze_id, target_cell and ball_seq are added by the publisher of plan/route.
struct Route {
  RouteStatus status = RouteStatus::kInvalid;
  std::optional<Cell> ball_cell;
  std::vector<BoardPoint> target_points_mm;  // empty unless status is Valid
  std::optional<int> distance_to_exit_cells;
};

}  // namespace ondos
