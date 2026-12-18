// Planning on a maze (IF-04): the distance map (BFS) and the route, the same code for Vision and for training.
// Body: C (PORTING.md section 5).
#pragma once

#include <cstddef>
#include <optional>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/maze_grid.h"
#include "ondos/route.h"

namespace ondos {

// steps[row][col] from every cell to the target; kUnreachableSteps where no path exists.
using DistanceMap = std::vector<std::vector<int>>;

constexpr int kUnreachableSteps = -1;
constexpr std::size_t kMaxRoutePoints = 3;

// target_cell empty = the exit marker (section 8 of PORTING.md, target_cell = null). Throws std::invalid_argument
// for a maze that does not validate or a target outside the maze.
DistanceMap build_distance_map(const MazeGrid& maze, std::optional<Cell> target_cell = std::nullopt);

// Route for a ball at a board-frame point; steps is the distance map of the same maze and target. From each cell
// the route steps to the open neighbour with the smallest distance; ties are decided in the order N, E, S, W.
Route plan_route(const MazeGrid& maze, const DistanceMap& steps, BoardPoint ball);

}  // namespace ondos
