// What MazeView draws (E.5), worked out without ImGui so that it can be tested: the walls with the latest hits, the
// path from the ball to the target, the target and the ball, all in board millimetres. The TypeScript MazeView
// (control-station/src/renderer/mazeView.ts) is the specification; the target cell is new (PORTING.md section 8).
#pragma once

#include <optional>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/freshness.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"

namespace ondos::control_station {

// Max ages of the inputs (IF-04, reader E); older ones count as missing.
inline constexpr double kBallMaxAgeMs = 200.0;
inline constexpr double kRouteMaxAgeMs = 300.0;
inline constexpr double kEditStateMaxAgeMs = 2000.0;

struct WallHit {
  Cell cell;
  msg::WallSide side = msg::WallSide::kN;
  double shown_until_s = 0.0;
};

// The latest message of every topic the view reads.
struct MazeInputs {
  std::optional<MazeGrid> maze;     // empty: no maze yet, or one that cannot be drawn
  std::optional<Cell> target_cell;  // of vision/maze; empty = the exit marker
  std::optional<msg::PlanDistanceMap> distance_map;
  std::optional<msg::PlanRoute> route;
  Freshness route_freshness{kRouteMaxAgeMs};
  std::optional<msg::EditState> edit_state;
  Freshness edit_state_freshness{kEditStateMaxAgeMs};
  std::optional<msg::VisionBall> ball;
  Freshness ball_freshness{kBallMaxAgeMs};
  std::vector<WallHit> wall_hits;
};

struct WallLine {
  BoardPoint start;
  BoardPoint end;
  bool is_hit = false;
};

struct SceneBall {
  BoardPoint centre;
  bool is_live = false;  // false: lost or too old, drawn at its last place as a ring
};

struct MazeScene {
  MazeGrid maze;
  std::optional<Cell> target_cell;
  BoardPoint target;              // the exit marker (also for the exit cell), or the centre of the target cell
  std::vector<WallLine> walls;    // hit walls last, so they are drawn on top
  std::vector<BoardPoint> path;   // from the ball to the target; empty while there is none to show
  bool has_no_path = false;       // Vision says that no path leads to the target
  std::optional<SceneBall> ball;  // empty before the first vision/ball
};

// The maze of a vision/maze message; empty when it cannot be drawn (a size of 0, walls of another size, or a target
// outside the maze, which IF-07 rejects).
std::optional<MazeGrid> read_maze(const msg::VisionMaze& message);

bool is_in_maze(const MazeGrid& maze, Cell cell);

// The cells from start to the target, both included, by the rule of plan_route (IF-04). Empty when start is outside
// the maze or has no path, or when the map does not belong to this maze, so that a wrong path is never drawn.
std::vector<Cell> path_to_target(const MazeGrid& maze, const DistanceMap& steps, Cell start);

// Empty while there is no maze.
std::optional<MazeScene> build_maze_scene(const MazeInputs& inputs, double now_s);

// Board millimetres to pixels of the view and back: the whole maze as large as fits, centred, north (+y) up.
class MazeScale {
 public:
  struct Pixel {
    double x = 0.0;
    double y = 0.0;
  };

  MazeScale(const MazeGrid& maze, double width_px, double height_px);

  [[nodiscard]] Pixel point_px(BoardPoint point) const;
  [[nodiscard]] double length_px(double length_mm) const;
  // The cell at a pixel; empty outside the maze.
  [[nodiscard]] std::optional<Cell> cell_at(const MazeGrid& maze, Pixel pixel) const;

 private:
  double px_per_mm_;
  Pixel top_left_px_;
  BoardPoint top_left_;
};

}  // namespace ondos::control_station
