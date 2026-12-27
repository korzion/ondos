// A MazeGrid is immutable, so a scan's maze gets its exit cell, its maze_id or the ball size of the variable by a copy
// with one field changed (Python's dataclasses.replace). Internal to the maze scan and VisionNode.
#pragma once

#include <string_view>
#include <utility>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::vision {

inline MazeGrid with_field(const MazeGrid& maze, std::string_view field, Json value) {
  Json fields = maze.to_json();
  fields[std::string(field)] = std::move(value);
  return MazeGrid::from_json(fields);
}

inline MazeGrid with_exit(const MazeGrid& maze, Cell exit_cell, BoardPoint exit_mm) {
  Json fields = maze.to_json();
  fields["exit_cell"] = {{"row", exit_cell.row}, {"col", exit_cell.col}};
  fields["exit_x_mm"] = exit_mm.x_mm;
  fields["exit_y_mm"] = exit_mm.y_mm;
  return MazeGrid::from_json(fields);
}

// IF-04: without an exit marker the exit fields give the selected target, its cell and the cell centre.
inline MazeGrid with_exit_at_target(const MazeGrid& maze, Cell target_cell) {
  return with_exit(maze, target_cell, maze.cell_centre_mm(target_cell));
}

}  // namespace ondos::vision
