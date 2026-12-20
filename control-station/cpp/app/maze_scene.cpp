#include "app/maze_scene.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <exception>

namespace ondos::control_station {
namespace {

constexpr double kMarginPx = 12.0;

struct SideFlag {
  msg::WallSide side;
  std::uint8_t flag;
};
constexpr std::array<SideFlag, 4> kSides{{{msg::WallSide::kN, kWallNorth},
                                          {msg::WallSide::kE, kWallEast},
                                          {msg::WallSide::kS, kWallSouth},
                                          {msg::WallSide::kW, kWallWest}}};

bool has_maze_shape(const MazeGrid& maze, const DistanceMap& steps) {
  return steps.size() == static_cast<std::size_t>(maze.rows()) &&
         std::all_of(steps.begin(), steps.end(), [&maze](const std::vector<int>& row) {
           return row.size() == static_cast<std::size_t>(maze.cols());
         });
}

int steps_at(const DistanceMap& steps, Cell cell) {
  return steps.at(static_cast<std::size_t>(cell.row)).at(static_cast<std::size_t>(cell.col));
}

// N is the +y side of a cell, E the +x side (IF-04).
WallLine wall_line(const MazeGrid& maze, Cell cell, msg::WallSide side, bool is_hit) {
  const BoardPoint centre = maze.cell_centre_mm(cell);
  const double half_cell_mm = maze.cell_size_mm() / 2.0;
  const double west_mm = centre.x_mm - half_cell_mm;
  const double east_mm = centre.x_mm + half_cell_mm;
  const double south_mm = centre.y_mm - half_cell_mm;
  const double north_mm = centre.y_mm + half_cell_mm;
  switch (side) {
    case msg::WallSide::kN:
      return {{west_mm, north_mm}, {east_mm, north_mm}, is_hit};
    case msg::WallSide::kE:
      return {{east_mm, south_mm}, {east_mm, north_mm}, is_hit};
    case msg::WallSide::kS:
      return {{west_mm, south_mm}, {east_mm, south_mm}, is_hit};
    case msg::WallSide::kW:
      break;
  }
  return {{west_mm, south_mm}, {west_mm, north_mm}, is_hit};
}

// Every wall of every cell (a wall between two cells comes twice), then the walls hit a moment ago.
std::vector<WallLine> wall_lines(const MazeGrid& maze, const std::vector<WallHit>& hits, double now_s) {
  std::vector<WallLine> lines;
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      for (const SideFlag& side : kSides) {
        if ((maze.walls(Cell{row, col}) & side.flag) != 0) {
          lines.push_back(wall_line(maze, Cell{row, col}, side.side, false));
        }
      }
    }
  }
  for (const WallHit& hit : hits) {
    if (hit.shown_until_s > now_s) {
      lines.push_back(wall_line(maze, hit.cell, hit.side, true));
    }
  }
  return lines;
}

// The route of the maze and target shown, while it is fresh and the playfield is clear; nullptr otherwise, so that a
// hand in the playfield, a stopped Vision, a new maze or a new target never leaves an old path on the screen.
const msg::PlanRoute* current_route(const MazeInputs& inputs, double now_s) {
  const bool is_clear = inputs.edit_state == msg::EditState::kClear && inputs.edit_state_freshness.is_fresh(now_s);
  if (!is_clear || !inputs.route || !inputs.route_freshness.is_fresh(now_s)) {
    return nullptr;
  }
  const msg::PlanRoute& route = *inputs.route;
  const bool is_current = route.maze_id == inputs.maze->maze_id() && route.target_cell == inputs.target_cell;
  return is_current ? &route : nullptr;
}

std::optional<SceneBall> scene_ball(const MazeInputs& inputs, double now_s) {
  if (!inputs.ball) {
    return std::nullopt;
  }
  const bool is_live = inputs.ball->is_visible && inputs.ball_freshness.is_fresh(now_s);
  return SceneBall{{inputs.ball->x_mm, inputs.ball->y_mm}, is_live};
}

// From the ball (or the centre of its cell while the ball is lost) through the cell centres to the target.
std::vector<BoardPoint> path_points(const MazeInputs& inputs, const msg::PlanRoute& route,
                                    const std::optional<SceneBall>& ball, BoardPoint target) {
  const MazeGrid& maze = *inputs.maze;
  const std::optional<msg::PlanDistanceMap>& map = inputs.distance_map;
  if (route.status != msg::RouteStatus::kValid || !route.ball_cell || !map || map->maze_id != maze.maze_id() ||
      map->target_cell != inputs.target_cell) {
    return {};
  }
  const std::vector<Cell> cells = path_to_target(maze, map->steps, *route.ball_cell);
  if (cells.empty()) {
    return {};
  }
  std::vector<BoardPoint> points{ball && ball->is_live ? ball->centre : maze.cell_centre_mm(cells.front())};
  for (std::size_t i = 1; i + 1 < cells.size(); ++i) {
    points.push_back(maze.cell_centre_mm(cells[i]));
  }
  points.push_back(target);  // the exit marker is not always in the centre of its cell (IF-04)
  return points;
}

}  // namespace

std::optional<MazeGrid> read_maze(const msg::VisionMaze& message) {
  // vision/maze has the fields of a maze file and these two.
  Json fields = message_fields(message);
  fields.erase("target_cell");
  fields.erase("source");
  try {
    const MazeGrid maze = MazeGrid::from_json(fields);
    if (message.target_cell && !is_in_maze(maze, *message.target_cell)) {
      return std::nullopt;
    }
    return maze;
  } catch (const std::exception&) {
    return std::nullopt;  // the view says "No maze"
  }
}

bool is_in_maze(const MazeGrid& maze, Cell cell) {
  return cell.row >= 0 && cell.row < maze.rows() && cell.col >= 0 && cell.col < maze.cols();
}

std::vector<Cell> path_to_target(const MazeGrid& maze, const DistanceMap& steps, Cell start) {
  if (!maze.validate() || !has_maze_shape(maze, steps) || !is_in_maze(maze, start)) {
    return {};
  }
  std::vector<Cell> path{start};
  try {
    while (steps_at(steps, path.back()) != 0) {
      const Route route = plan_route(maze, steps, maze.cell_centre_mm(path.back()));  // the next few cells
      if (route.status != RouteStatus::kValid) {
        return {};
      }
      for (const BoardPoint& point : route.target_points_mm) {
        const std::optional<Cell> next = maze.cell_of(point);
        // Every step comes one closer to the target, which also ends the loop on a map of another maze.
        if (!next || steps_at(steps, *next) != steps_at(steps, path.back()) - 1) {
          return {};
        }
        path.push_back(*next);
      }
    }
  } catch (const std::exception&) {
    return {};  // plan_route refuses a map that does not belong to the maze
  }
  return path;
}

std::optional<MazeScene> build_maze_scene(const MazeInputs& inputs, double now_s) {
  if (!inputs.maze) {
    return std::nullopt;
  }
  const MazeGrid& maze = *inputs.maze;
  // The rule of planning.cpp: the exit cell as target is the exit marker, where Vision sends the ball.
  const bool is_exit_target = !inputs.target_cell || *inputs.target_cell == maze.exit_cell();
  const BoardPoint target = is_exit_target ? maze.exit_mm() : maze.cell_centre_mm(*inputs.target_cell);
  const std::optional<SceneBall> ball = scene_ball(inputs, now_s);
  const msg::PlanRoute* route = current_route(inputs, now_s);
  const bool has_no_path = route != nullptr && route->status == msg::RouteStatus::kNoPath;
  const std::vector<BoardPoint> path =
      route != nullptr ? path_points(inputs, *route, ball, target) : std::vector<BoardPoint>{};
  return MazeScene{maze, inputs.target_cell, target, wall_lines(maze, inputs.wall_hits, now_s), path, has_no_path,
                   ball};
}

MazeScale::MazeScale(const MazeGrid& maze, double width_px, double height_px) {
  const double width_mm = maze.cols() * maze.cell_size_mm();
  const double height_mm = maze.rows() * maze.cell_size_mm();
  const double both_margins_px = 2.0 * kMarginPx;
  px_per_mm_ =
      std::max(0.0, std::min((width_px - both_margins_px) / width_mm, (height_px - both_margins_px) / height_mm));
  top_left_px_ = {(width_px - width_mm * px_per_mm_) / 2.0, (height_px - height_mm * px_per_mm_) / 2.0};
  top_left_ = {maze.origin_mm().x_mm, maze.origin_mm().y_mm + height_mm};
}

MazeScale::Pixel MazeScale::point_px(BoardPoint point) const {
  return {top_left_px_.x + length_px(point.x_mm - top_left_.x_mm),
          top_left_px_.y + length_px(top_left_.y_mm - point.y_mm)};
}

double MazeScale::length_px(double length_mm) const { return length_mm * px_per_mm_; }

std::optional<Cell> MazeScale::cell_at(const MazeGrid& maze, Pixel pixel) const {
  if (px_per_mm_ <= 0.0) {
    return std::nullopt;  // the view is too small to show the maze
  }
  return maze.cell_of({top_left_.x_mm + (pixel.x - top_left_px_.x) / px_per_mm_,
                       top_left_.y_mm - (pixel.y - top_left_px_.y) / px_per_mm_});
}

}  // namespace ondos::control_station
