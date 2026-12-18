// Comparison test of the MazeGrid, distance map and route port (CONTRIBUTING, C++ port).
//
// The old Python code (shared.mazes: MazeGrid, build_distance_map, plan_route) was given the maze files of
// golden/mazes/python_maze_golden.json: the maze files of the repository and small ones written by hand, valid and
// not. Its answers are saved there (see golden/mazes/README.md). The C++ code gets the same files and must accept
// and refuse the same ones, call the same ones valid, write the same file, and give the same drawing, cell centres,
// distance map and, for every probe point, the same cell and route.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "maze_test_support.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"

namespace ondos {
namespace {

// Python loads these and finds the wrong shape of walls in validate(); the C++ object keeps one flag per cell and
// refuses them when it is made (golden/mazes/README.md, known difference).
const std::set<std::string> kRefusedAtLoadOnlyInCpp = {"walls_too_few_rows", "walls_row_too_short", "walls_empty"};

const Json& python_golden() {
  static const Json golden = [] {
    std::ifstream input(std::filesystem::path(ONDOS_MAZE_GOLDEN_DIR) / "python_maze_golden.json", std::ios::binary);
    return Json::parse(input);
  }();
  return golden;
}

std::optional<MazeGrid> load_or_refuse(const Json& maze_file) {
  try {
    return MazeGrid::from_json(maze_file);
  } catch (const std::runtime_error&) {
    return std::nullopt;
  }
}

Json cell_json(const std::optional<Cell>& cell) {
  return cell ? Json::array({cell->row, cell->col}) : Json(nullptr);
}

Json points_json(const std::vector<BoardPoint>& points) {
  Json list = Json::array();
  for (const BoardPoint& point : points) {
    list.push_back({point.x_mm, point.y_mm});
  }
  return list;
}

void expect_same_geometry_and_routes(const MazeGrid& maze, const Json& python, int& compared_cells,
                                     int& compared_routes) {
  EXPECT_EQ(maze.to_ascii(), python.at("ascii").get<std::string>());

  const DistanceMap steps = build_distance_map(maze);
  EXPECT_EQ(Json(steps), python.at("steps"));
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      const BoardPoint centre = maze.cell_centre_mm(Cell{row, col});
      EXPECT_EQ(Json::array({centre.x_mm, centre.y_mm}), python.at("cell_centres_mm").at(row).at(col))
          << "cell " << row << ", " << col;
      ++compared_cells;
    }
  }

  for (const Json& probe : python.at("routes")) {
    const BoardPoint point{probe.at("point_mm").at(0).get<double>(), probe.at("point_mm").at(1).get<double>()};
    SCOPED_TRACE("point " + probe.at("point_mm").dump());
    EXPECT_EQ(cell_json(maze.cell_of(point)), probe.at("cell_of"));
    const Route route = plan_route(maze, steps, point);
    EXPECT_EQ(std::string(to_string(route.status)), probe.at("status").get<std::string>());
    EXPECT_EQ(cell_json(route.ball_cell), probe.at("ball_cell"));
    EXPECT_EQ(points_json(route.target_points_mm), probe.at("target_points_mm"));
    EXPECT_EQ(route.distance_to_exit_cells ? Json(*route.distance_to_exit_cells) : Json(nullptr),
              probe.at("distance_to_exit_cells"));
    ++compared_routes;
  }
}

TEST(MazeComparison, EveryMazeFileGetsTheAnswersOfThePythonCode) {
  const Json& cases = python_golden().at("cases");
  const maze_test::TemporaryFile saved("ondos_maze_comparison_test_saved.json");
  int accepted = 0;
  int valid = 0;
  int compared_cells = 0;
  int compared_routes = 0;
  for (const Json& python : cases) {
    const std::string name = python.at("name").get<std::string>();
    SCOPED_TRACE(name);
    const std::optional<MazeGrid> maze = load_or_refuse(python.at("maze_file"));
    if (kRefusedAtLoadOnlyInCpp.count(name) != 0) {
      EXPECT_TRUE(python.at("accepted").get<bool>());
      EXPECT_FALSE(python.at("is_valid").get<bool>());
      EXPECT_FALSE(maze.has_value());
      continue;
    }
    ASSERT_EQ(maze.has_value(), python.at("accepted").get<bool>());
    if (!maze) {
      continue;
    }
    ++accepted;
    maze->save(saved.path());
    EXPECT_EQ(maze_test::read_bytes(saved.path()), python.at("saved_text").get<std::string>());
    ASSERT_EQ(maze->validate(), python.at("is_valid").get<bool>());
    if (!maze->validate()) {
      EXPECT_THROW(build_distance_map(*maze), std::invalid_argument);
      continue;
    }
    ++valid;
    expect_same_geometry_and_routes(*maze, python, compared_cells, compared_routes);
  }
  // The numbers of the golden file, so that a file that was cut short cannot pass.
  EXPECT_EQ(cases.size(), 59U);
  EXPECT_EQ(accepted, 27);
  EXPECT_EQ(valid, 18);
  EXPECT_EQ(compared_cells, 512);
  EXPECT_EQ(compared_routes, 692);
}

}  // namespace
}  // namespace ondos
