// The parts of MazeView's picture that the TypeScript app did not have: a selected target (PORTING.md section 8), and
// mazes and maps that must not be drawn. Today's behaviour is compared in maze_view_comparison_test.cpp.
#include "app/maze_scene.h"

#include <gtest/gtest.h>

#include <vector>

#include "open_room.h"

namespace ondos::control_station {
namespace {

constexpr double kNowS = 1000.0;
constexpr Cell kTarget{2, 2};
constexpr BoardPoint kTargetCentre{40.0, 40.0};

void expect_point(BoardPoint point, BoardPoint expected) {
  EXPECT_DOUBLE_EQ(point.x_mm, expected.x_mm);
  EXPECT_DOUBLE_EQ(point.y_mm, expected.y_mm);
}

// Everything fresh, the playfield clear, no ball: the path starts in the centre of the start cell.
MazeInputs fresh_inputs(std::optional<Cell> target_cell) {
  MazeInputs inputs;
  inputs.maze = read_maze(open_room::maze(target_cell));
  inputs.target_cell = target_cell;
  inputs.distance_map = open_room::distance_map(target_cell);
  inputs.route = open_room::route(open_room::kStartCell, target_cell);
  inputs.route_freshness.mark(kNowS);
  inputs.edit_state = msg::EditState::kClear;
  inputs.edit_state_freshness.mark(kNowS);
  return inputs;
}

TEST(MazeScene, WithoutASelectedTargetTheExitMarkerIsTheTarget) {
  const auto scene = build_maze_scene(fresh_inputs(std::nullopt), kNowS);
  ASSERT_TRUE(scene);
  expect_point(scene->target, {open_room::kExitXMm, open_room::kExitYMm});
  ASSERT_EQ(scene->path.size(), 5U);
  expect_point(scene->path.back(), scene->target);
}

// IF-04: with a visible exit marker the exit fields still give the marker, so the path ends at target_cell.
TEST(MazeScene, ThePathEndsInTheCentreOfASelectedTarget) {
  const auto scene = build_maze_scene(fresh_inputs(kTarget), kNowS);
  ASSERT_TRUE(scene);
  expect_point(scene->target, kTargetCentre);
  ASSERT_EQ(scene->path.size(), 3U);
  expect_point(scene->path[0], {-40.0, 40.0});
  expect_point(scene->path[1], {0.0, 40.0});
  expect_point(scene->path[2], kTargetCentre);
}

// As in planning.cpp: the exit cell as target sends the ball to the marker, not to the centre (40, -40) of the cell.
TEST(MazeScene, TheExitCellAsTargetIsTheExitMarker) {
  const auto scene = build_maze_scene(fresh_inputs(open_room::kExitCell), kNowS);
  ASSERT_TRUE(scene);
  expect_point(scene->target, {open_room::kExitXMm, open_room::kExitYMm});
  ASSERT_EQ(scene->path.size(), 5U);
  expect_point(scene->path.back(), {open_room::kExitXMm, open_room::kExitYMm});
}

TEST(MazeScene, ARouteToTheOldTargetIsNotDrawn) {
  MazeInputs inputs = fresh_inputs(kTarget);
  inputs.route = open_room::route(open_room::kStartCell);
  EXPECT_TRUE(build_maze_scene(inputs, kNowS)->path.empty());
}

TEST(MazeScene, AMapToTheOldTargetIsNotUsed) {
  MazeInputs inputs = fresh_inputs(kTarget);
  inputs.distance_map = open_room::distance_map();
  EXPECT_TRUE(build_maze_scene(inputs, kNowS)->path.empty());
}

TEST(MazeScene, NoPathIsSaidOnlyForTheCurrentTarget) {
  MazeInputs inputs = fresh_inputs(kTarget);
  inputs.route->status = msg::RouteStatus::kNoPath;
  EXPECT_TRUE(build_maze_scene(inputs, kNowS)->has_no_path);
  inputs.route->target_cell = std::nullopt;
  EXPECT_FALSE(build_maze_scene(inputs, kNowS)->has_no_path);
}

TEST(MazeScene, AMazeThatCannotBeDrawnIsNoMaze) {
  msg::VisionMaze wrong_walls = open_room::maze();
  wrong_walls.walls.pop_back();
  EXPECT_FALSE(read_maze(wrong_walls));

  msg::VisionMaze no_cells = open_room::maze();
  no_cells.cell_size_mm = 0.0;
  EXPECT_FALSE(read_maze(no_cells));

  EXPECT_FALSE(read_maze(open_room::maze(Cell{3, 0})));  // a target outside the maze
  EXPECT_FALSE(build_maze_scene(MazeInputs{}, kNowS));
}

// The cases of shared/mazes/mazes.test.ts.
TEST(PathToTarget, DecidesEqualDistancesInTheOrderNESW) {
  const std::vector<Cell> expected{{2, 0}, {2, 1}, {2, 2}, {1, 2}, {0, 2}};
  EXPECT_EQ(path_to_target(*read_maze(open_room::maze()), open_room::distance_map().steps, {2, 0}), expected);
}

TEST(PathToTarget, IsOnlyTheTargetCellFromTheTargetCell) {
  const std::vector<Cell> expected{open_room::kExitCell};
  EXPECT_EQ(path_to_target(*read_maze(open_room::maze()), open_room::distance_map().steps, open_room::kExitCell),
            expected);
}

TEST(PathToTarget, IsEmptyOutsideTheMazeAndOnAMapThatDoesNotFit) {
  const MazeGrid maze = *read_maze(open_room::maze());
  EXPECT_TRUE(path_to_target(maze, open_room::distance_map().steps, {3, 0}).empty());
  EXPECT_TRUE(path_to_target(maze, {{1, 0}, {2, 3}}, {0, 0}).empty());                     // another size
  EXPECT_TRUE(path_to_target(maze, {{9, 9, 0}, {9, 9, 9}, {9, 9, 9}}, {2, 0}).empty());    // never one step closer
  EXPECT_TRUE(path_to_target(maze, {{-1, -1, 0}, {-1, -1, -1}, {-1, -1, -1}}, {2, 0}).empty());  // no path
}

TEST(MazeScale, NorthIsUpAndAPixelFindsItsCell) {
  const MazeGrid maze = *read_maze(open_room::maze());
  const MazeScale scale(maze, 624.0, 324.0);  // 300 px for 120 mm, centred in the wider view
  const MazeScale::Pixel far_left = scale.point_px(maze.cell_centre_mm({2, 0}));
  EXPECT_DOUBLE_EQ(far_left.x, 212.0);
  EXPECT_DOUBLE_EQ(far_left.y, 62.0);
  EXPECT_EQ(scale.cell_at(maze, far_left), (Cell{2, 0}));
  EXPECT_EQ(scale.cell_at(maze, {412.0, 262.0}), (Cell{0, 2}));
  EXPECT_FALSE(scale.cell_at(maze, {100.0, 162.0}));  // left of the maze
}

TEST(MazeScale, AViewWithoutRoomHasNoCells) {
  const MazeGrid maze = *read_maze(open_room::maze());
  EXPECT_FALSE(MazeScale(maze, 10.0, 10.0).cell_at(maze, {5.0, 5.0}));
}

}  // namespace
}  // namespace ondos::control_station
