// PathPlanner (C.5): distance map and route of the current maze, computed by the shared planning code.
#pragma once

#include <optional>
#include <string>

#include "ondos/cell.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/route.h"
#include "ondos/vision/ball_state.h"

namespace ondos::vision {

// Keeps the distance map of the current maze and answers every ball sample with a route.
class PathPlanner {
 public:
  // Distance map of a new maze, kept for route(). target_cell is the selected target (PORTING.md section 8); empty =
  // the exit marker, which is all the Python planner knows.
  // ASSUMPTION: C.5 does not say what a maze that is not valid gives. Nothing is returned, also for a target outside
  // the maze, and the planner keeps no maze, so route() answers invalid instead of throwing.
  std::optional<DistanceMap> build(const MazeGrid& maze, std::optional<Cell> target_cell = std::nullopt);

  // Route for one ball sample; invalid without a valid maze or while the ball is not visible.
  [[nodiscard]] Route route(const BallState& ball) const;

  // Forget the maze: after a changed or failed scan the old route must not be used.
  void invalidate();

  // ASSUMPTION (#47): C.5 gives PathPlanner no maze_id. plan/route carries the maze_id of the maze its route was
  // planned on, so the planner tells the publisher which maze that is. Empty without a valid maze.
  [[nodiscard]] std::optional<std::string> maze_id() const;

  // ASSUMPTION (#303): the same for the target_cell of plan/route and plan/distance_map. Empty for the exit marker
  // and without a valid maze, as target_cell = null in the messages.
  [[nodiscard]] std::optional<Cell> target_cell() const;

 private:
  struct Plan {
    MazeGrid maze;
    DistanceMap steps;
    std::optional<Cell> target_cell;
  };

  std::optional<Plan> plan_;
};

}  // namespace ondos::vision
