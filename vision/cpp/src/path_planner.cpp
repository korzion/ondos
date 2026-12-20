#include "ondos/vision/path_planner.h"

#include <stdexcept>

namespace ondos::vision {

std::optional<DistanceMap> PathPlanner::build(const MazeGrid& maze, std::optional<Cell> target_cell) {
  invalidate();
  try {
    plan_ = Plan{maze, build_distance_map(maze, target_cell), target_cell};
  } catch (const std::invalid_argument&) {
    return std::nullopt;
  }
  return plan_->steps;
}

Route PathPlanner::route(const BallState& ball) const {
  if (!plan_ || !ball.is_visible) {
    return Route{};  // status invalid, with no cell, points or distance
  }
  // The filtered position, the same one vision/ball publishes; it is still used while the filter predicts.
  return plan_route(plan_->maze, plan_->steps, BoardPoint{ball.x_mm, ball.y_mm});
}

void PathPlanner::invalidate() { plan_.reset(); }

std::optional<std::string> PathPlanner::maze_id() const {
  if (!plan_) {
    return std::nullopt;
  }
  return plan_->maze.maze_id();
}

std::optional<Cell> PathPlanner::target_cell() const {
  if (!plan_) {
    return std::nullopt;
  }
  return plan_->target_cell;
}

}  // namespace ondos::vision
