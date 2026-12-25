// A MazeGrid is immutable, so a scan's maze gets its exit cell, its maze_id or the ball size of the variable by a copy
// with one field changed (Python's dataclasses.replace). Internal to the maze scan.
#pragma once

#include <string_view>
#include <utility>

#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::vision {

inline MazeGrid with_field(const MazeGrid& maze, std::string_view field, Json value) {
  Json fields = maze.to_json();
  fields[std::string(field)] = std::move(value);
  return MazeGrid::from_json(fields);
}

}  // namespace ondos::vision
