// WallSegment: one wall of the maze for the physics of TrainEnv (walls on cell edges, IF-04).
#pragma once

#include <vector>

#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

// One wall on a cell edge, by the centre of the edge in the board frame.
struct WallSegment {
  bool is_along_x = false;  // true for a wall on an N or S edge
  double centre_x_mm = 0.0;
  double centre_y_mm = 0.0;
};

// Every wall of the maze once, in the order the cells are read (row by row, then N, E, S, W). An inner wall is flagged
// in both neighbouring cells (IF-04); walls closer than 0.001 mm are the same wall.
std::vector<WallSegment> wall_segments(const MazeGrid& maze);

}  // namespace ondos::auto_controller
