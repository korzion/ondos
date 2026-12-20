// A small maze for the MazeView tests, as Vision publishes it: 3 x 3 cells of 40 mm without inner walls, centred on the
// board origin, start in the far left cell (2, 0), exit marker in the near right cell (0, 2).
#pragma once

#include <cstdlib>
#include <optional>
#include <string>
#include <vector>

#include "ondos/cell.h"
#include "ondos/generated/messages.h"

namespace ondos::control_station::open_room {

inline constexpr char kMazeId[] = "open-room";
inline constexpr int kSize = 3;
inline constexpr Cell kStartCell{2, 0};
inline constexpr Cell kExitCell{0, 2};
// The exit marker is not in the centre (40, -40) of its cell.
inline constexpr double kExitXMm = 45.0;
inline constexpr double kExitYMm = -38.0;

inline msg::VisionMaze maze(std::optional<Cell> target_cell = std::nullopt) {
  msg::VisionMaze message;
  message.maze_id = kMazeId;
  message.cell_size_mm = 40.0;
  message.rows = kSize;
  message.cols = kSize;
  message.origin_x_mm = -60.0;
  message.origin_y_mm = -60.0;
  message.walls = {{12, 4, 6}, {8, 0, 2}, {9, 1, 3}};
  message.wall_thickness_mm = 3.0;
  message.wall_height_mm = 10.0;
  message.start_cell = kStartCell;
  message.exit_cell = kExitCell;
  message.exit_x_mm = kExitXMm;
  message.exit_y_mm = kExitYMm;
  message.exit_radius_mm = 10.0;
  message.ball_diameter_mm = 12.7;
  message.target_cell = target_cell;
  return message;
}

// Without inner walls the distance is the number of rows plus the number of columns between two cells.
inline msg::PlanDistanceMap distance_map(std::optional<Cell> target_cell = std::nullopt) {
  const Cell target = target_cell.value_or(kExitCell);
  msg::PlanDistanceMap message;
  message.maze_id = kMazeId;
  message.rows = kSize;
  message.cols = kSize;
  message.target_cell = target_cell;
  for (int row = 0; row < kSize; ++row) {
    std::vector<int> steps;
    for (int col = 0; col < kSize; ++col) {
      steps.push_back(std::abs(row - target.row) + std::abs(col - target.col));
    }
    message.steps.push_back(steps);
  }
  return message;
}

inline msg::PlanRoute route(Cell ball_cell, std::optional<Cell> target_cell = std::nullopt) {
  msg::PlanRoute message;
  message.maze_id = kMazeId;
  message.target_cell = target_cell;
  message.status = msg::RouteStatus::kValid;
  message.ball_cell = ball_cell;
  return message;
}

}  // namespace ondos::control_station::open_room
