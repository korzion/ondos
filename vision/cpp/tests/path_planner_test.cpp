// PathPlanner (C.5) on the example maze file: 2 x 2 cells of 40 mm centred on the board origin, start (0, 0),
// exit (0, 1), one wall between the two front cells. The behaviours of vision/tests/test_path_planner.py, then the
// selected target cell, which the Python planner does not have.
#include <gtest/gtest.h>

#include <limits>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/path_planner.h"

namespace ondos::vision {
namespace {

constexpr BoardPoint kStartMm{-20.0, -20.0};  // centre of the start cell (0, 0)

MazeGrid example_maze() { return MazeGrid::load(ONDOS_EXAMPLE_MAZE_FILE); }

// The example maze with the -x border of cell (0, 0) open: it loads, and validate() refuses it.
MazeGrid maze_with_an_open_border() {
  Json fields = example_maze().to_json();
  fields["walls"] = {{10, 14}, {9, 3}};
  return MazeGrid::from_json(fields);
}

// A ball at rest at a board-frame point; a predicted or lost ball has no measurement in this frame.
BallState ball_at(BoardPoint position, bool is_visible = true, bool is_predicted = false) {
  BallState ball;
  ball.x_mm = position.x_mm;
  ball.y_mm = position.y_mm;
  ball.is_visible = is_visible;
  ball.is_predicted = is_predicted;
  if (is_visible && !is_predicted) {
    ball.meas_x_mm = position.x_mm;
    ball.meas_y_mm = position.y_mm;
  }
  return ball;
}

PathPlanner planner_with_example_maze() {
  PathPlanner planner;
  planner.build(example_maze());
  return planner;
}

using Points = std::vector<std::vector<double>>;

Points points_of(const Route& route) {
  Points points;
  for (const BoardPoint& point : route.target_points_mm) {
    points.push_back({point.x_mm, point.y_mm});
  }
  return points;
}

// plan/route: invalid = no valid maze or ball not visible; no cell, no points and no distance.
void expect_no_route(const Route& route) {
  EXPECT_EQ(route.status, RouteStatus::kInvalid);
  EXPECT_FALSE(route.ball_cell.has_value());
  EXPECT_TRUE(route.target_points_mm.empty());
  EXPECT_FALSE(route.distance_to_exit_cells.has_value());
}

TEST(PathPlanner, BuildGivesTheDistanceMapOfTheMaze) {
  PathPlanner planner;
  EXPECT_EQ(planner.build(example_maze()), std::optional<DistanceMap>(DistanceMap{{3, 0}, {2, 1}}));
}

TEST(PathPlanner, RouteForAVisibleBall) {
  const Route route = planner_with_example_maze().route(ball_at(kStartMm));
  EXPECT_EQ(route.status, RouteStatus::kValid);
  EXPECT_EQ(route.ball_cell, std::optional<Cell>(Cell{0, 0}));
  EXPECT_EQ(points_of(route), (Points{{-20.0, 20.0}, {20.0, 20.0}, {20.0, -20.0}}));
  EXPECT_EQ(route.distance_to_exit_cells, std::optional<int>(3));
}

TEST(PathPlanner, RouteContinuesWhileTheFilterPredictsTheBall) {
  const Route route = planner_with_example_maze().route(ball_at(kStartMm, true, true));
  EXPECT_EQ(route.status, RouteStatus::kValid);
}

TEST(PathPlanner, RouteStartsFromTheFilteredPositionNotFromTheMeasurement) {
  BallState ball = ball_at(kStartMm);
  ball.meas_x_mm = 20.0;  // this frame's measurement is in the exit cell (0, 1)
  EXPECT_EQ(planner_with_example_maze().route(ball).ball_cell, std::optional<Cell>(Cell{0, 0}));
}

TEST(PathPlanner, RouteIsInvalidWhileTheBallIsNotVisible) {
  expect_no_route(planner_with_example_maze().route(ball_at(kStartMm, false)));
}

TEST(PathPlanner, RouteIsInvalidForAPositionThatIsNotAFiniteNumber) {
  // The Python planner raises here; a ball sample must not stop Vision.
  const PathPlanner planner = planner_with_example_maze();
  const double not_a_number = std::numeric_limits<double>::quiet_NaN();
  const double infinity = std::numeric_limits<double>::infinity();
  expect_no_route(planner.route(ball_at(BoardPoint{not_a_number, -20.0})));
  expect_no_route(planner.route(ball_at(BoardPoint{-20.0, infinity})));
  expect_no_route(planner.route(ball_at(BoardPoint{-infinity, not_a_number})));
}

TEST(PathPlanner, RouteIsInvalidBeforeAMazeIsBuilt) { expect_no_route(PathPlanner().route(ball_at(kStartMm))); }

TEST(PathPlanner, RouteIsInvalidAfterInvalidate) {
  PathPlanner planner = planner_with_example_maze();
  planner.invalidate();
  expect_no_route(planner.route(ball_at(kStartMm)));
}

TEST(PathPlanner, AMazeThatIsNotValidGivesNoMapAndReplacesTheOldMaze) {
  PathPlanner planner = planner_with_example_maze();
  EXPECT_FALSE(planner.build(maze_with_an_open_border()).has_value());
  expect_no_route(planner.route(ball_at(kStartMm)));
}

TEST(PathPlanner, MazeIdIsTheIdOfTheBuiltMaze) {
  EXPECT_EQ(planner_with_example_maze().maze_id(), std::optional<std::string>("example-2x2"));
}

TEST(PathPlanner, MazeIdIsEmptyBeforeAMazeIsBuilt) { EXPECT_FALSE(PathPlanner().maze_id().has_value()); }

TEST(PathPlanner, MazeIdIsEmptyAfterInvalidate) {
  PathPlanner planner = planner_with_example_maze();
  planner.invalidate();
  EXPECT_FALSE(planner.maze_id().has_value());
}

TEST(PathPlanner, MazeIdIsEmptyAfterAMazeThatIsNotValid) {
  PathPlanner planner = planner_with_example_maze();
  planner.build(maze_with_an_open_border());
  EXPECT_FALSE(planner.maze_id().has_value());
}

// A selected target cell (PORTING.md section 8). The far left cell (1, 0) is one step from the start cell and two
// steps from the exit cell; its centre is (-20, 20).
constexpr Cell kSelectedTarget{1, 0};

TEST(PathPlanner, BuildWithASelectedTargetGivesTheDistanceMapToIt) {
  PathPlanner planner;
  EXPECT_EQ(planner.build(example_maze(), kSelectedTarget), std::optional<DistanceMap>(DistanceMap{{1, 2}, {0, 1}}));
}

TEST(PathPlanner, RouteLeadsToTheSelectedTargetAndEndsAtItsCentre) {
  PathPlanner planner;
  planner.build(example_maze(), kSelectedTarget);

  const Route from_the_exit_cell = planner.route(ball_at(BoardPoint{20.0, -20.0}));
  EXPECT_EQ(from_the_exit_cell.status, RouteStatus::kValid);
  EXPECT_EQ(points_of(from_the_exit_cell), (Points{{20.0, 20.0}, {-20.0, 20.0}}));
  EXPECT_EQ(from_the_exit_cell.distance_to_exit_cells, std::optional<int>(2));

  const Route in_the_target_cell = planner.route(ball_at(BoardPoint{-30.0, 10.0}));
  EXPECT_EQ(points_of(in_the_target_cell), (Points{{-20.0, 20.0}}));
  EXPECT_EQ(in_the_target_cell.distance_to_exit_cells, std::optional<int>(0));
}

TEST(PathPlanner, TargetCellIsTheSelectedTargetOfTheBuiltMaze) {
  PathPlanner planner;
  planner.build(example_maze(), kSelectedTarget);
  EXPECT_EQ(planner.target_cell(), std::optional<Cell>(kSelectedTarget));
}

TEST(PathPlanner, TargetCellIsEmptyForTheExitMarkerAndWithoutAMaze) {
  PathPlanner planner;
  EXPECT_FALSE(planner.target_cell().has_value());
  planner.build(example_maze(), kSelectedTarget);
  planner.build(example_maze());
  EXPECT_FALSE(planner.target_cell().has_value()) << "built again for the exit marker";
  planner.build(example_maze(), kSelectedTarget);
  planner.invalidate();
  EXPECT_FALSE(planner.target_cell().has_value()) << "after invalidate";
}

TEST(PathPlanner, ATargetOutsideTheMazeGivesNoMapAndReplacesTheOldMaze) {
  PathPlanner planner = planner_with_example_maze();
  EXPECT_FALSE(planner.build(example_maze(), Cell{2, 0}).has_value());
  expect_no_route(planner.route(ball_at(kStartMm)));
  EXPECT_FALSE(planner.maze_id().has_value());
  EXPECT_FALSE(planner.target_cell().has_value());
}

}  // namespace
}  // namespace ondos::vision
