// Cells and their neighbours in a maze (IF-04), shared by MazeGrid and the planning functions.
#pragma once

#include <array>
#include <cstdint>
#include <vector>

#include "ondos/cell.h"
#include "ondos/maze_grid.h"

namespace ondos {

struct NeighbourStep {
  std::uint8_t wall;  // the wall flag of the side
  int row_step;
  int col_step;
};

// The neighbour on each side, in the order N, E, S, W. The route breaks ties in this order, so every maze and ball
// cell has exactly one route (IF-04).
inline constexpr std::array<NeighbourStep, 4> kNeighbourSteps = {{
    {kWallNorth, 1, 0},
    {kWallEast, 0, 1},
    {kWallSouth, -1, 0},
    {kWallWest, 0, -1},
}};

inline bool is_in_grid(const MazeGrid& maze, Cell cell) {
  return cell.row >= 0 && cell.row < maze.rows() && cell.col >= 0 && cell.col < maze.cols();
}

// The neighbours that no wall separates from the cell, in the order N, E, S, W. In a maze that validates the outer
// borders are closed, so every neighbour is inside the grid.
inline std::vector<Cell> open_neighbours(const MazeGrid& maze, Cell cell) {
  std::vector<Cell> neighbours;
  for (const NeighbourStep& step : kNeighbourSteps) {
    if ((maze.walls(cell) & step.wall) == 0) {
      neighbours.push_back(Cell{cell.row + step.row_step, cell.col + step.col_step});
    }
  }
  return neighbours;
}

}  // namespace ondos
