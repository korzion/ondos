// The point of the target on the board (IF-04, PORTING.md section 8).
#pragma once

#include <optional>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/maze_grid.h"

namespace ondos::vision {

// The centre of the selected target cell; without a selected target the centre of the exit marker.
[[nodiscard]] inline BoardPoint target_mm(const MazeGrid& maze, std::optional<Cell> target_cell) {
  return target_cell ? maze.cell_centre_mm(*target_cell) : maze.exit_mm();
}

}  // namespace ondos::vision
