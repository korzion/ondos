#include "ondos/planning.h"

#include <cstddef>
#include <deque>
#include <stdexcept>

#include "maze_cells.h"

namespace ondos {
namespace {

int steps_at(const DistanceMap& steps, Cell cell) {
  return steps.at(static_cast<std::size_t>(cell.row)).at(static_cast<std::size_t>(cell.col));
}

Cell next_cell(const MazeGrid& maze, const DistanceMap& steps, Cell cell) {
  std::optional<Cell> next;
  for (const Cell neighbour : open_neighbours(maze, cell)) {
    // Strictly smaller only: with equal distances the earlier side in N, E, S, W keeps its place.
    if (!next || steps_at(steps, neighbour) < steps_at(steps, *next)) {
      next = neighbour;
    }
  }
  if (!next) {
    throw std::invalid_argument("the distance map does not belong to maze " + maze.maze_id());
  }
  return *next;
}

std::vector<BoardPoint> target_points_mm(const MazeGrid& maze, const DistanceMap& steps, Cell ball_cell) {
  if (steps_at(steps, ball_cell) == 0) {
    // In the target cell the only point is the target itself: the exit marker in the exit cell (IF-04).
    // ASSUMPTION: for a selected target cell it is the cell centre, which is_on_exit measures against (C-R4). A
    // selected target that is the exit cell gets the exit marker, as the map cannot tell the two apart.
    return {ball_cell == maze.exit_cell() ? maze.exit_mm() : maze.cell_centre_mm(ball_cell)};
  }
  std::vector<BoardPoint> points;
  Cell cell = ball_cell;
  while (steps_at(steps, cell) != 0 && points.size() < kMaxRoutePoints) {
    cell = next_cell(maze, steps, cell);
    points.push_back(maze.cell_centre_mm(cell));
  }
  return points;
}

}  // namespace

DistanceMap build_distance_map(const MazeGrid& maze, std::optional<Cell> target_cell) {
  // With an open outer border a neighbour would lie outside the grid.
  if (!maze.validate()) {
    throw std::invalid_argument("maze " + maze.maze_id() + " is not valid");
  }
  const Cell target = target_cell.value_or(maze.exit_cell());
  if (!is_in_grid(maze, target)) {
    throw std::invalid_argument("the target cell is outside maze " + maze.maze_id());
  }
  DistanceMap steps(static_cast<std::size_t>(maze.rows()),
                    std::vector<int>(static_cast<std::size_t>(maze.cols()), kUnreachableSteps));
  const auto steps_of = [&](Cell cell) -> int& {
    return steps[static_cast<std::size_t>(cell.row)][static_cast<std::size_t>(cell.col)];
  };
  steps_of(target) = 0;
  std::deque<Cell> cells_to_visit{target};
  while (!cells_to_visit.empty()) {
    const Cell cell = cells_to_visit.front();
    cells_to_visit.pop_front();
    for (const Cell neighbour : open_neighbours(maze, cell)) {
      if (steps_of(neighbour) != kUnreachableSteps) {
        continue;
      }
      steps_of(neighbour) = steps_of(cell) + 1;
      cells_to_visit.push_back(neighbour);
    }
  }
  return steps;
}

Route plan_route(const MazeGrid& maze, const DistanceMap& steps, BoardPoint ball) {
  Route route;
  route.ball_cell = maze.cell_of(ball);
  if (!route.ball_cell) {
    route.status = RouteStatus::kInvalid;
    return route;
  }
  const int distance_cells = steps_at(steps, *route.ball_cell);
  if (distance_cells == kUnreachableSteps) {
    route.status = RouteStatus::kNoPath;
    return route;
  }
  route.status = RouteStatus::kValid;
  route.target_points_mm = target_points_mm(maze, steps, *route.ball_cell);
  route.distance_to_exit_cells = distance_cells;
  return route;
}

}  // namespace ondos
