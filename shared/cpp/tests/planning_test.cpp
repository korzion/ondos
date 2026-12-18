// Distance map and route (IF-04). Mazes: the example file (2 x 2, exit (0, 1)) and an open room of 3 x 3 cells of
// 40 mm centred on the board origin, so the cell centres are at -40, 0 and 40 mm.
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "maze_test_support.h"
#include "ondos/json.h"
#include "ondos/planning.h"

namespace ondos {
namespace {

using maze_test::changed_example;
using maze_test::changed_fields;
using maze_test::example_path;

MazeGrid example_maze() { return MazeGrid::load(example_path()); }

MazeGrid open_room() { return MazeGrid::from_json(maze_test::open_room_fields()); }

// The two cells of column 0 are closed on all four sides; the exit cell (0, 1) is open only to cell (1, 1).
MazeGrid maze_with_closed_cells() { return changed_example({{"walls", {{15, 14}, {15, 11}}}}); }

Route route_at(const MazeGrid& maze, double x_mm, double y_mm, std::optional<Cell> target_cell = std::nullopt) {
  return plan_route(maze, build_distance_map(maze, target_cell), BoardPoint{x_mm, y_mm});
}

std::vector<std::vector<double>> points_of(const Route& route) {
  std::vector<std::vector<double>> points;
  for (const BoardPoint& point : route.target_points_mm) {
    points.push_back({point.x_mm, point.y_mm});
  }
  return points;
}

using Points = std::vector<std::vector<double>>;

// The example message of a topic in shared/interfaces/examples/messages.json (IF-04); they describe the example maze.
Json example_message(const std::string& topic) {
  std::ifstream input(std::filesystem::path(ONDOS_INTERFACES_DIR) / "examples" / "messages.json", std::ios::binary);
  const Json messages = Json::parse(input);  // kept in a variable: the loop below reads from it
  for (const Json& example : messages.at("examples")) {
    if (example.at("topic").get<std::string>() == topic) {
      return example.at("msg");
    }
  }
  throw std::runtime_error("no example message of " + topic);
}

TEST(DistanceMap, OfTheExampleMazeIsTheExampleMessage) {
  EXPECT_EQ(Json(build_distance_map(example_maze())), example_message("plan/distance_map").at("steps"));
}

TEST(DistanceMap, EveryCellIsOneStepMoreThanItsSmallestOpenNeighbour) {
  for (const MazeGrid& maze : {example_maze(), open_room()}) {
    const DistanceMap steps = build_distance_map(maze);
    for (int row = 0; row < maze.rows(); ++row) {
      for (int col = 0; col < maze.cols(); ++col) {
        if (Cell{row, col} == maze.exit_cell()) {
          continue;
        }
        // Wall flag, row step and col step of N, E, S, W (IF-04), written out again here.
        const int sides[4][3] = {{1, 1, 0}, {2, 0, 1}, {4, -1, 0}, {8, 0, -1}};
        int smallest = -1;
        for (const auto& side : sides) {
          if ((maze.walls(Cell{row, col}) & side[0]) != 0) {
            continue;
          }
          const int neighbour = steps.at(static_cast<std::size_t>(row + side[1])).at(static_cast<std::size_t>(col + side[2]));
          smallest = smallest < 0 || neighbour < smallest ? neighbour : smallest;
        }
        EXPECT_EQ(steps.at(static_cast<std::size_t>(row)).at(static_cast<std::size_t>(col)), smallest + 1)
            << maze.maze_id() << " cell " << row << ", " << col;
      }
    }
  }
}

TEST(Route, FromTheStartOfTheExampleMazeIsTheExampleMessage) {
  const Route route = route_at(example_maze(), -20.0, -20.0);
  const Json message = example_message("plan/route");
  EXPECT_EQ(std::string(to_string(route.status)), message.at("status").get<std::string>());
  ASSERT_TRUE(route.ball_cell.has_value());
  EXPECT_EQ((Json{{"row", route.ball_cell->row}, {"col", route.ball_cell->col}}), message.at("ball_cell"));
  EXPECT_EQ(Json(points_of(route)), message.at("target_points_mm"));
  EXPECT_EQ(Json(*route.distance_to_exit_cells), message.at("distance_to_exit_cells"));
}

TEST(DistanceMap, CountsTheStepsToTheExitAlongTheMaze) {
  EXPECT_EQ(build_distance_map(example_maze()), (DistanceMap{{3, 0}, {2, 1}}));
  EXPECT_EQ(build_distance_map(open_room()), (DistanceMap{{2, 1, 0}, {3, 2, 1}, {4, 3, 2}}));
}

TEST(DistanceMap, CellsWithoutAPathToTheExitAreUnreachable) {
  EXPECT_EQ(build_distance_map(maze_with_closed_cells()), (DistanceMap{{-1, 0}, {-1, 1}}));
}

TEST(DistanceMap, AMazeThatIsNotValidIsRefused) {
  const MazeGrid open_border = changed_example({{"walls", {{10, 14}, {9, 3}}}});
  EXPECT_THROW(build_distance_map(open_border), std::invalid_argument);
}

TEST(DistanceMap, LeadsToASelectedTargetCell) {
  EXPECT_EQ(build_distance_map(open_room(), Cell{2, 0}), (DistanceMap{{2, 3, 4}, {1, 2, 3}, {0, 1, 2}}));
  EXPECT_EQ(build_distance_map(open_room(), Cell{0, 2}), build_distance_map(open_room()));
  EXPECT_THROW(build_distance_map(open_room(), Cell{3, 0}), std::invalid_argument);
  EXPECT_THROW(build_distance_map(open_room(), Cell{0, -1}), std::invalid_argument);
}

TEST(Route, FromTheStartOfTheExampleMaze) {
  const Route route = route_at(example_maze(), -20.0, -20.0);
  EXPECT_EQ(route.status, RouteStatus::kValid);
  EXPECT_EQ(route.ball_cell, std::optional<Cell>(Cell{0, 0}));
  EXPECT_EQ(points_of(route), (Points{{-20.0, 20.0}, {20.0, 20.0}, {20.0, -20.0}}));
  EXPECT_EQ(route.distance_to_exit_cells, std::optional<int>(3));
}

TEST(Route, EqualDistancesAreDecidedInTheOrderNorthEastSouthWest) {
  const auto first_point = [](int exit_row, int exit_col, double exit_x_mm, double exit_y_mm, double ball_x_mm,
                              double ball_y_mm) {
    const MazeGrid room = MazeGrid::from_json(changed_fields({{"rows", 3},
                                                              {"cols", 3},
                                                              {"origin_x_mm", -60.0},
                                                              {"origin_y_mm", -60.0},
                                                              {"walls", {{12, 4, 6}, {8, 0, 2}, {9, 1, 3}}},
                                                              {"start_cell", nullptr},
                                                              {"exit_cell", {{"row", exit_row}, {"col", exit_col}}},
                                                              {"exit_x_mm", exit_x_mm},
                                                              {"exit_y_mm", exit_y_mm}}));
    return points_of(route_at(room, ball_x_mm, ball_y_mm)).front();
  };
  EXPECT_EQ(first_point(2, 2, 40.0, 40.0, -40.0, -40.0), (std::vector<double>{-40.0, 0.0}))
      << "from (0, 0) north and east are both 3 steps away: north wins";
  EXPECT_EQ(first_point(0, 2, 40.0, -40.0, 0.0, 0.0), (std::vector<double>{40.0, 0.0}))
      << "from (1, 1) east and south are both 1 step away: east wins";
  EXPECT_EQ(first_point(0, 0, -40.0, -40.0, 0.0, 0.0), (std::vector<double>{0.0, -40.0}))
      << "from (1, 1) south and west are both 1 step away: south wins";
}

TEST(Route, HasAtMostThreePoints) {
  // From (2, 0) the exit is 4 steps away; east wins the tie twice, then the only shorter way is south.
  const Route route = route_at(open_room(), -40.0, 40.0);
  EXPECT_EQ(points_of(route), (Points{{0.0, 40.0}, {40.0, 40.0}, {40.0, 0.0}}));
  EXPECT_EQ(route.distance_to_exit_cells, std::optional<int>(4));
}

TEST(Route, EndsAtTheCentreOfTheExitCellAndInTheExitCellAtTheExitMarker) {
  const MazeGrid off_centre_marker = changed_example({{"exit_x_mm", 25.0}, {"exit_y_mm", -15.0}});
  const Route next_to_the_exit = route_at(off_centre_marker, 20.0, 20.0);
  EXPECT_EQ(next_to_the_exit.ball_cell, std::optional<Cell>(Cell{1, 1}));
  EXPECT_EQ(points_of(next_to_the_exit), (Points{{20.0, -20.0}}));
  EXPECT_EQ(next_to_the_exit.distance_to_exit_cells, std::optional<int>(1));

  const Route in_the_exit_cell = route_at(off_centre_marker, 10.0, -30.0);
  EXPECT_EQ(in_the_exit_cell.status, RouteStatus::kValid);
  EXPECT_EQ(in_the_exit_cell.ball_cell, std::optional<Cell>(Cell{0, 1}));
  EXPECT_EQ(points_of(in_the_exit_cell), (Points{{25.0, -15.0}}));
  EXPECT_EQ(in_the_exit_cell.distance_to_exit_cells, std::optional<int>(0));
}

TEST(Route, ABallInACellWithoutAPathGivesNoPath) {
  const Route route = route_at(maze_with_closed_cells(), -20.0, -20.0);
  EXPECT_EQ(route.status, RouteStatus::kNoPath);
  EXPECT_EQ(route.ball_cell, std::optional<Cell>(Cell{0, 0}));
  EXPECT_TRUE(route.target_points_mm.empty());
  EXPECT_FALSE(route.distance_to_exit_cells.has_value());
}

TEST(Route, ABallOutsideTheGridGivesInvalid) {
  const Route route = route_at(example_maze(), -50.0, 0.0);
  EXPECT_EQ(route.status, RouteStatus::kInvalid);
  EXPECT_FALSE(route.ball_cell.has_value());
  EXPECT_TRUE(route.target_points_mm.empty());
  EXPECT_FALSE(route.distance_to_exit_cells.has_value());
}

TEST(Route, InAMazeWithASingleRow) {
  // One row of three cells, exit in the right cell (0, 2).
  const MazeGrid corridor = changed_example({{"rows", 1},
                                             {"cols", 3},
                                             {"origin_x_mm", -60.0},
                                             {"origin_y_mm", -20.0},
                                             {"walls", {{13, 5, 7}}},
                                             {"exit_cell", {{"row", 0}, {"col", 2}}},
                                             {"exit_x_mm", 40.0},
                                             {"exit_y_mm", 0.0}});
  EXPECT_EQ(build_distance_map(corridor), (DistanceMap{{2, 1, 0}}));
  const Route route = route_at(corridor, -40.0, 0.0);
  EXPECT_EQ(points_of(route), (Points{{0.0, 0.0}, {40.0, 0.0}}));
  EXPECT_EQ(route.distance_to_exit_cells, std::optional<int>(2));
}

TEST(Route, LeadsToASelectedTargetCellAndEndsAtItsCentre) {
  const Cell target{2, 0};  // the far left cell; its centre is (-40, 40)
  // From the exit cell (0, 2) north and west are both 3 steps away: north wins twice, then only west is shorter.
  const Route from_the_exit_cell = route_at(open_room(), 40.0, -40.0, target);
  EXPECT_EQ(from_the_exit_cell.status, RouteStatus::kValid);
  EXPECT_EQ(points_of(from_the_exit_cell), (Points{{40.0, 0.0}, {40.0, 40.0}, {0.0, 40.0}}));
  EXPECT_EQ(from_the_exit_cell.distance_to_exit_cells, std::optional<int>(4));

  EXPECT_EQ(points_of(route_at(open_room(), 0.0, 40.0, target)), (Points{{-40.0, 40.0}}));

  const Route in_the_target_cell = route_at(open_room(), -45.0, 35.0, target);
  EXPECT_EQ(in_the_target_cell.ball_cell, std::optional<Cell>(target));
  EXPECT_EQ(points_of(in_the_target_cell), (Points{{-40.0, 40.0}}));
  EXPECT_EQ(in_the_target_cell.distance_to_exit_cells, std::optional<int>(0));
}

TEST(Route, ASelectedTargetThatIsTheExitCellEndsAtTheExitMarker) {
  // ASSUMPTION of planning.cpp: the distance map of the exit cell is the same with and without a selection, so the
  // only point in that cell is the exit marker in both cases, also when the marker is off the cell centre.
  const MazeGrid off_centre_marker = changed_example({{"exit_x_mm", 25.0}, {"exit_y_mm", -15.0}});
  EXPECT_EQ(points_of(route_at(off_centre_marker, 10.0, -30.0, Cell{0, 1})), (Points{{25.0, -15.0}}));
}

}  // namespace
}  // namespace ondos
