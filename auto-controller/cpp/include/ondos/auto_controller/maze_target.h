// A maze with another target than its exit, for the training and the Evaluator.
#pragma once

#include <vector>

#include "ondos/cell.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

// The maze with its exit in the centre of the target cell. TrainEnv uses the exit only as the target (route, reward,
// end of the episode), so this gives the same episodes as a selected target (IF-04, vision/maze target_cell). Throws
// std::invalid_argument for a cell outside the maze and for its start cell.
[[nodiscard]] MazeGrid with_target(const MazeGrid& maze, const Cell& target);

// Every cell a target can be in: all but the start cell.
[[nodiscard]] std::vector<Cell> possible_targets(const MazeGrid& maze);

}  // namespace ondos::auto_controller
