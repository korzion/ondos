#include "ondos/auto_controller/maze_target.h"

#include <stdexcept>
#include <string>

#include "ondos/board_point.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

MazeGrid with_target(const MazeGrid& maze, const Cell& target) {
  if (target.row < 0 || target.row >= maze.rows() || target.col < 0 || target.col >= maze.cols() ||
      target == maze.start_cell()) {
    throw std::invalid_argument("target cell (" + std::to_string(target.row) + ", " + std::to_string(target.col) +
                                ") is outside maze " + maze.maze_id() + " or its start cell");
  }
  const BoardPoint centre_mm = maze.cell_centre_mm(target);
  Json fields = maze.to_json();
  fields["exit_cell"] = {{"row", target.row}, {"col", target.col}};
  fields["exit_x_mm"] = centre_mm.x_mm;
  fields["exit_y_mm"] = centre_mm.y_mm;
  return MazeGrid::from_json(fields);
}

std::vector<Cell> possible_targets(const MazeGrid& maze) {
  std::vector<Cell> cells;
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const Cell cell{row, col};
      if (cell != maze.start_cell()) {
        cells.push_back(cell);
      }
    }
  }
  return cells;
}

}  // namespace ondos::auto_controller
