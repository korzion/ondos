// MazeGrid (C.5, IF-04): the example maze file is 2 x 2 cells of 40 mm, start (0, 0), exit (0, 1).
#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>

#include "maze_test_support.h"
#include "ondos/maze_grid.h"

namespace ondos {
namespace {

using maze_test::changed_example;
using maze_test::changed_fields;
using maze_test::example_fields;
using maze_test::example_path;

// 2 rows x 3 columns of 25 mm cells centred on the board origin; the walls do not matter for the cell geometry.
MazeGrid wide_maze() {
  return changed_example({{"rows", 2},
                          {"cols", 3},
                          {"cell_size_mm", 25.0},
                          {"origin_x_mm", -37.5},
                          {"origin_y_mm", -25.0},
                          {"walls", {{0, 0, 0}, {0, 0, 0}}}});
}

void expect_point(BoardPoint point, double x_mm, double y_mm) {
  EXPECT_EQ(point.x_mm, x_mm);
  EXPECT_EQ(point.y_mm, y_mm);
}

TEST(MazeGrid, LoadGivesEveryFieldOfTheExampleFile) {
  const MazeGrid maze = MazeGrid::load(example_path());
  EXPECT_EQ(maze.maze_id(), "example-2x2");
  EXPECT_EQ(maze.cell_size_mm(), 40.0);
  EXPECT_EQ(maze.rows(), 2);
  EXPECT_EQ(maze.cols(), 2);
  expect_point(maze.origin_mm(), -40.0, -40.0);
  EXPECT_EQ(maze.walls(Cell{0, 0}), 14);
  EXPECT_EQ(maze.walls(Cell{0, 1}), 14);
  EXPECT_EQ(maze.walls(Cell{1, 0}), 9);
  EXPECT_EQ(maze.walls(Cell{1, 1}), 3);
  EXPECT_EQ(maze.wall_thickness_mm(), 4.0);
  EXPECT_EQ(maze.wall_height_mm(), 10.0);
  EXPECT_EQ(maze.start_cell(), std::optional<Cell>(Cell{0, 0}));
  EXPECT_EQ(maze.exit_cell(), (Cell{0, 1}));
  expect_point(maze.exit_mm(), 20.0, -20.0);
  EXPECT_EQ(maze.exit_radius_mm(), 8.0);
  EXPECT_EQ(maze.ball_diameter_mm(), 12.0);
}

TEST(MazeGrid, AStartCellThatIsLeftOutOrNullIsUnknown) {
  Json without_the_field = example_fields();
  without_the_field.erase("start_cell");
  EXPECT_FALSE(MazeGrid::from_json(without_the_field).start_cell().has_value());
  EXPECT_FALSE(changed_example({{"start_cell", nullptr}}).start_cell().has_value());
}

TEST(MazeGrid, AFileThatIsNotAMazeFileIsRefused) {
  Json without_the_exit = example_fields();
  without_the_exit.erase("exit_cell");
  EXPECT_THROW(MazeGrid::from_json(without_the_exit), std::runtime_error);
  EXPECT_THROW(changed_example({{"extra", 1}}), std::runtime_error);
  EXPECT_THROW(changed_example({{"rows", "2"}}), std::runtime_error);
  EXPECT_THROW(changed_example({{"cell_size_mm", 0.0}}), std::runtime_error);
  EXPECT_THROW(changed_example({{"walls", {{14, 16}, {9, 3}}}}), std::runtime_error);
  EXPECT_THROW(MazeGrid::from_json(Json::array()), std::runtime_error);
  EXPECT_THROW(MazeGrid::load(example_path().parent_path() / "no_such_maze.json"), std::runtime_error);
}

TEST(MazeGrid, AFileWithANumberTooLargeForADoubleIsRefusedAsAnyOtherBadFile) {
  // The JSON library reports such a number with an exception of its own that is not a parse error. A caller that
  // loads a list of maze files catches std::runtime_error, as load() promises, and must not be left with another type.
  const std::string height = "\"wall_height_mm\": 10.0";
  std::string text = maze_test::read_bytes(example_path());
  const std::size_t position = text.find(height);
  ASSERT_NE(position, std::string::npos);
  text.replace(position, height.size(), "\"wall_height_mm\": 1e999");
  const maze_test::TemporaryFile file("ondos_maze_grid_test_overflow.json");
  std::ofstream(file.path(), std::ios::binary) << text;

  EXPECT_THROW(MazeGrid::load(file.path()), std::runtime_error);
}

TEST(MazeGrid, WallsOfAnotherShapeThanRowsAndColsAreRefused) {
  // The object keeps one flag per cell, so it cannot hold a grid of another shape.
  EXPECT_THROW(changed_example({{"walls", {{14, 14}}}}), std::runtime_error);
  EXPECT_THROW(changed_example({{"walls", {{14, 14}, {9}}}}), std::runtime_error);
}

TEST(MazeGrid, SaveThenLoadGivesTheSameMaze) {
  const maze_test::TemporaryFile file("ondos_maze_grid_test_saved.json");
  const MazeGrid maze = MazeGrid::load(example_path());
  maze.save(file.path());
  EXPECT_EQ(MazeGrid::load(file.path()).to_json(), maze.to_json());
  EXPECT_EQ(maze.to_json(), example_fields());
}

TEST(MazeGrid, ASavedFileUsesLfLineEndingsEndsWithOneNewlineAndWritesAnUnknownStartAsNull) {
  const maze_test::TemporaryFile file("ondos_maze_grid_test_saved_without_start.json");
  changed_example({{"start_cell", nullptr}}).save(file.path());
  const std::string data = maze_test::read_bytes(file.path());
  EXPECT_EQ(data.find('\r'), std::string::npos);
  ASSERT_GE(data.size(), 2U);
  EXPECT_EQ(data.substr(data.size() - 2), "}\n");
  EXPECT_TRUE(Json::parse(data).at("start_cell").is_null());
  EXPECT_FALSE(MazeGrid::load(file.path()).start_cell().has_value());
}

TEST(MazeGrid, ACellCentreUsesTheColumnForXAndTheRowForY) {
  const MazeGrid maze = wide_maze();
  expect_point(maze.cell_centre_mm(Cell{0, 0}), -25.0, -12.5);
  expect_point(maze.cell_centre_mm(Cell{0, 2}), 25.0, -12.5);
  expect_point(maze.cell_centre_mm(Cell{1, 1}), 0.0, 12.5);
  // In the example file the exit marker is in the centre of its cell.
  expect_point(MazeGrid::load(example_path()).cell_centre_mm(Cell{0, 1}), 20.0, -20.0);
}

TEST(MazeGrid, CellOfGivesTheCellOfAPointAndNothingOutsideTheGrid) {
  const MazeGrid maze = wide_maze();
  EXPECT_EQ(maze.cell_of(BoardPoint{-30.0, -20.0}), std::optional<Cell>(Cell{0, 0}));
  EXPECT_EQ(maze.cell_of(BoardPoint{30.0, 20.0}), std::optional<Cell>(Cell{1, 2}));
  EXPECT_EQ(maze.cell_of(BoardPoint{-12.5, 0.0}), std::optional<Cell>(Cell{1, 1}));  // a border belongs to the next cell
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      EXPECT_EQ(maze.cell_of(maze.cell_centre_mm(Cell{row, col})), std::optional<Cell>(Cell{row, col}));
    }
  }
  // Just outside the -x and -y borders: not rounded into row or column 0.
  EXPECT_FALSE(maze.cell_of(BoardPoint{-37.6, 0.0}).has_value());
  EXPECT_FALSE(maze.cell_of(BoardPoint{0.0, -25.1}).has_value());
  EXPECT_FALSE(maze.cell_of(BoardPoint{37.5, 0.0}).has_value());
  EXPECT_FALSE(maze.cell_of(BoardPoint{0.0, 25.0}).has_value());
}

TEST(MazeGrid, TheExampleMazeIsValidAlsoWithoutAStartCell) {
  EXPECT_TRUE(MazeGrid::load(example_path()).validate());
  EXPECT_TRUE(changed_example({{"start_cell", nullptr}}).validate());
}

TEST(MazeGrid, AMazeWithInconsistentWallsIsNotValid) {
  EXPECT_FALSE(changed_example({{"walls", {{10, 14}, {9, 3}}}}).validate()) << "the front border of cell (0, 0) is open";
  EXPECT_FALSE(changed_example({{"walls", {{14, 12}, {9, 3}}}}).validate()) << "the right border of cell (0, 1) is open";
  EXPECT_FALSE(changed_example({{"walls", {{12, 14}, {9, 3}}}}).validate())
      << "cell (0, 0) has no wall to the east, cell (0, 1) has one to the west";
  EXPECT_FALSE(changed_example({{"walls", {{14, 14}, {13, 3}}}}).validate())
      << "cell (1, 0) has a wall to the south, cell (0, 0) has none to the north";
}

TEST(MazeGrid, AMazeWithAStartOrExitOutOfPlaceIsNotValid) {
  EXPECT_FALSE(changed_example({{"start_cell", {{"row", 0}, {"col", 1}}}}).validate()) << "start is the exit cell";
  EXPECT_FALSE(changed_example({{"start_cell", {{"row", 2}, {"col", 0}}}}).validate()) << "start outside the grid";
  EXPECT_FALSE(changed_example({{"exit_cell", {{"row", 0}, {"col", 2}}}}).validate()) << "exit outside the grid";
  EXPECT_FALSE(changed_example({{"exit_x_mm", -20.0}}).validate()) << "the exit marker is in another cell";
}

TEST(MazeGrid, ToAsciiDrawsTheFarRowOnTopWithWallsStartAndExit) {
  EXPECT_EQ(MazeGrid::load(example_path()).to_ascii(), "#####\n"
                                                       "#...#\n"
                                                       "#.#.#\n"
                                                       "#x#E#\n"
                                                       "#####");
  // No wall touches the centre of an open room; without a start cell no x is drawn.
  EXPECT_EQ(changed_example({{"walls", {{12, 6}, {9, 3}}}, {"start_cell", nullptr}}).to_ascii(), "#####\n"
                                                                                                 "#...#\n"
                                                                                                 "#...#\n"
                                                                                                 "#..E#\n"
                                                                                                 "#####");
}

}  // namespace
}  // namespace ondos
