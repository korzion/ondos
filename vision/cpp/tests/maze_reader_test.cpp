// Unit tests of MazeReader (#302) on synthetic top-down images of the team's six mazes, with a stub calibrator
// (vision/tests/test_maze_reader.py). The camera noise is C++'s (maze_layouts.h), so these images are not Python's;
// maze_reader_comparison_test.cpp compares with Python on the same images.
#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <vector>

#include "maze_layouts.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/maze_reader.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision::tests {
namespace {

constexpr double kExitCentreToleranceMm = 1.0;
constexpr double kCameraHeightMm = 400.0;
constexpr double kLowCameraHeightMm = 250.0;  // wall tops on the outer lines are seen 3 mm out: more than the band
constexpr double kNoiseSigma = 6.0;
constexpr double kHalf = 0.5;

const std::vector<MazeGrid>& mazes() {
  static const std::vector<MazeGrid> all = all_mazes();
  return all;
}

// A MazeReader with the default control variables; the variables and the calibrator must outlive it.
MazeReader reader_of(const StubCalibrator& calibrator, const VisionVariables& variables) {
  return MazeReader(kGrid, variables, calibrator);
}

std::optional<MazeGrid> scan_of(const cv::Mat& image, const StubCalibrator& calibrator = StubCalibrator()) {
  const VisionVariables variables;
  MazeReader reader = reader_of(calibrator, variables);
  return reader.scan(image);
}

Json walls_of(const MazeGrid& maze) { return maze.to_json().at("walls"); }

MazeGrid with_walls(const MazeGrid& maze, const Json& walls) {
  Json fields = maze.to_json();
  fields["walls"] = walls;
  return MazeGrid::from_json(fields);
}

// The maze with the E wall of (row, col) and the W wall of its neighbour switched.
MazeGrid with_east_wall_switched(const MazeGrid& maze, int row, int col) {
  Json walls = walls_of(maze);
  walls[row][col] = walls[row][col].get<int>() ^ kWallEast;
  walls[row][col + 1] = walls[row][col + 1].get<int>() ^ kWallWest;
  return with_walls(maze, walls);
}

// The first cell whose E side is open (has_wall false) or closed (has_wall true), and not on the last column.
Cell first_cell_with_east_side(const MazeGrid& maze, bool has_wall) {
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col + 1 < maze.cols(); ++col) {
      if (((maze.walls(Cell{row, col}) & kWallEast) != 0) == has_wall) {
        return Cell{row, col};
      }
    }
  }
  ADD_FAILURE() << "no such cell in " << maze.maze_id();
  return Cell{};
}

void expect_reads(const MazeGrid& expected, const std::optional<MazeGrid>& scanned, const std::string& name) {
  ASSERT_TRUE(scanned) << name;
  EXPECT_EQ(walls_of(*scanned).dump(), walls_of(expected).dump()) << name;
  EXPECT_EQ(scanned->exit_cell(), expected.exit_cell()) << name;
  EXPECT_NEAR(scanned->exit_mm().x_mm, expected.exit_mm().x_mm, kExitCentreToleranceMm) << name;
  EXPECT_NEAR(scanned->exit_mm().y_mm, expected.exit_mm().y_mm, kExitCentreToleranceMm) << name;
}

void expect_failure(const cv::Mat& image, msg::EditReason reason, const StubCalibrator& calibrator = StubCalibrator()) {
  const VisionVariables variables;
  MazeReader reader = reader_of(calibrator, variables);
  EXPECT_FALSE(reader.scan(image));
  EXPECT_EQ(reader.last_failure_reason(), reason);
}

TEST(MazeReader, EachMazeIsReadExactly) {
  const VisionVariables variables;
  const StubCalibrator calibrator;
  for (const MazeGrid& maze : mazes()) {
    MazeReader reader = reader_of(calibrator, variables);
    expect_reads(maze, reader.scan(scene(maze)), maze.maze_id());
    EXPECT_FALSE(reader.last_failure_reason()) << maze.maze_id();
  }
}

TEST(MazeReader, WallTopsSeenFurtherOutAndCameraNoise) {
  // The camera above the board centre sees the wall tops shifted outward (parallax).
  SceneOptions options;
  options.camera_height_mm = kCameraHeightMm;
  options.noise_sigma = kNoiseSigma;
  for (const MazeGrid& maze : mazes()) {
    expect_reads(maze, scan_of(scene(maze, options), StubCalibrator(true, kCameraHeightMm)), maze.maze_id());
  }
}

TEST(MazeReader, WallTopsOfALowCameraAreFoundWithTheMeasuredHeight) {
  SceneOptions options;
  options.camera_height_mm = kLowCameraHeightMm;
  for (const MazeGrid& maze : mazes()) {
    expect_reads(maze, scan_of(scene(maze, options), StubCalibrator(true, kLowCameraHeightMm)), maze.maze_id());
  }
}

TEST(MazeReader, ParallaxBeforeCalibrateCameraUsesTheFallbackHeight) {
  SceneOptions options;
  options.camera_height_mm = kCameraHeightMm;
  expect_reads(mazes()[0], scan_of(scene(mazes()[0], options), StubCalibrator(true, std::nullopt)), "maze-1");
}

TEST(MazeReader, TheScannedMazeHasTheGridNumbersAndNoStartCell) {
  const std::optional<MazeGrid> scanned = scan_of(scene(mazes()[0]));
  ASSERT_TRUE(scanned);
  EXPECT_EQ(scanned->rows(), kGrid.rows);
  EXPECT_EQ(scanned->cols(), kGrid.cols);
  EXPECT_EQ(scanned->cell_size_mm(), kGrid.cell_size_mm);
  EXPECT_EQ(scanned->origin_mm().x_mm, kGrid.origin_x_mm);
  EXPECT_EQ(scanned->origin_mm().y_mm, kGrid.origin_y_mm);
  EXPECT_EQ(scanned->wall_thickness_mm(), kGrid.wall_thickness_mm);
  EXPECT_EQ(scanned->wall_height_mm(), kGrid.wall_height_mm);
  EXPECT_EQ(scanned->exit_radius_mm(), kGrid.exit_marker_side_mm / 2);
  EXPECT_FALSE(scanned->start_cell());  // no start marker on the plate: it comes from a matching file
  EXPECT_TRUE(scanned->validate());
}

TEST(MazeReader, TheBallDiameterComesFromTheVariableAtScanTime) {
  VisionVariables variables;
  ASSERT_FALSE(variables.apply({{"ball_diameter_mm", 12.5}}).is_rejected());
  const StubCalibrator calibrator;
  MazeReader reader = reader_of(calibrator, variables);
  const std::optional<MazeGrid> scanned = reader.scan(scene(mazes()[0]));
  ASSERT_TRUE(scanned);
  EXPECT_EQ(scanned->ball_diameter_mm(), 12.5);
}

TEST(MazeReader, ABrightRedBallOnAnOpenEdgeIsNotAWall) {
  // The light red ball is as bright as a wall; only its colour keeps the open edge under it open. The default red
  // range wraps through 179 to 0, so both ends of red are the ball.
  const MazeGrid& maze = mazes()[1];
  const Cell cell = first_cell_with_east_side(maze, false);
  SceneOptions options;
  options.ball_mm = BoardPoint{maze.origin_mm().x_mm + (cell.col + 1) * maze.cell_size_mm(),  // on the open edge
                               maze.origin_mm().y_mm + (cell.row + kHalf) * maze.cell_size_mm()};
  for (const Hsv ball_hsv : {kBallHsv, kBallHsvPastZero}) {
    options.ball_hsv = ball_hsv;
    expect_reads(maze, scan_of(scene(maze, options)), "hue " + std::to_string(ball_hsv.h));
  }
}

TEST(MazeReader, APlateWithoutInnerWallsReadsNoWallsFromNoise) {
  // With no white wall to split from the floor, the camera noise alone must not become walls.
  const MazeGrid& maze = mazes()[0];
  Json walls = walls_of(maze);
  for (int row = 0; row < maze.rows(); ++row) {
    for (int col = 0; col < maze.cols(); ++col) {
      int border = 0;
      border |= row == 0 ? kWallSouth : 0;
      border |= row == maze.rows() - 1 ? kWallNorth : 0;
      border |= col == 0 ? kWallWest : 0;
      border |= col == maze.cols() - 1 ? kWallEast : 0;
      walls[row][col] = walls[row][col].get<int>() & border;
    }
  }
  const MazeGrid open_room = with_walls(maze, walls);
  SceneOptions options;
  options.noise_sigma = kNoiseSigma;
  expect_reads(open_room, scan_of(scene(open_room, options)), "open room");
}

TEST(MazeReader, ABallOnTheExitMarkerHidesTheExit) {
  const MazeGrid& maze = mazes()[0];
  SceneOptions options;
  options.ball_mm = maze.exit_mm();
  expect_failure(scene(maze, options), msg::EditReason::kExitHidden);
}

TEST(MazeReader, AMissingExitMarkerIsHidden) {
  SceneOptions options;
  options.exit_side_mm = 2.0;
  expect_failure(scene(mazes()[0], options), msg::EditReason::kExitHidden);
}

TEST(MazeReader, WithASelectedTargetAHiddenExitMarkerGivesTheTargetAsTheExit) {
  const MazeGrid& maze = mazes()[0];
  const Cell target{4, 2};
  SceneOptions options;
  options.ball_mm = maze.exit_mm();
  const VisionVariables variables;
  const StubCalibrator calibrator;
  MazeReader reader = reader_of(calibrator, variables);
  const std::optional<MazeGrid> scanned = reader.scan(scene(maze, options), target);
  ASSERT_TRUE(scanned);
  EXPECT_FALSE(reader.is_exit_marker_found());
  EXPECT_EQ(walls_of(*scanned).dump(), walls_of(maze).dump());
  EXPECT_EQ(scanned->exit_cell(), target);
  EXPECT_DOUBLE_EQ(scanned->exit_mm().x_mm, -37.5);  // 8 x 8 cells of 25 mm around the board centre
  EXPECT_DOUBLE_EQ(scanned->exit_mm().y_mm, 12.5);
}

TEST(MazeReader, WithASelectedTargetAVisibleExitMarkerIsStillTheExit) {
  const VisionVariables variables;
  const StubCalibrator calibrator;
  MazeReader reader = reader_of(calibrator, variables);
  expect_reads(mazes()[0], reader.scan(scene(mazes()[0]), Cell{4, 2}), "target selected");
  EXPECT_TRUE(reader.is_exit_marker_found());
}

TEST(MazeReader, NoScanWithoutTheMarkers) {
  expect_failure(scene(mazes()[0]), msg::EditReason::kMarkersHidden, StubCalibrator(false));
}

TEST(MazeReader, AnExitMarkerOutsideTheGridIsNotValid) {
  SceneOptions options;
  options.exit_mm = BoardPoint{125.0, 0.0};  // on the plate, outside the 8 x 8 grid
  expect_failure(scene(mazes()[0], options), msg::EditReason::kScanInvalid);
}

TEST(MazeReader, AMovedWallIsReadAsMoved) {
  const MazeGrid& maze = mazes()[2];
  const Cell cell = first_cell_with_east_side(maze, true);
  const MazeGrid moved = with_east_wall_switched(maze, cell.row, cell.col);
  expect_reads(moved, scan_of(scene(moved)), "moved");
}

TEST(MazeReader, AValidScanClearsTheLastFailureReason) {
  const VisionVariables variables;
  const StubCalibrator calibrator;
  MazeReader reader = reader_of(calibrator, variables);
  SceneOptions hidden;
  hidden.ball_mm = mazes()[0].exit_mm();
  EXPECT_FALSE(reader.scan(scene(mazes()[0], hidden)));
  EXPECT_TRUE(reader.scan(scene(mazes()[0])));
  EXPECT_FALSE(reader.last_failure_reason());
}

TEST(MazeReader, MatchFindsTheFileOfTheSameLayout) {
  const VisionVariables variables;
  const StubCalibrator calibrator;
  const MazeReader reader = reader_of(calibrator, variables);
  const std::optional<MazeGrid> scanned = scan_of(scene(mazes()[3]));
  ASSERT_TRUE(scanned);
  const std::optional<MazeGrid> matched = reader.match(*scanned, mazes());
  ASSERT_TRUE(matched);
  EXPECT_EQ(matched->maze_id(), mazes()[3].maze_id());
  EXPECT_EQ(matched->start_cell(), mazes()[3].start_cell());
  EXPECT_EQ(matched->ball_diameter_mm(), scanned->ball_diameter_mm());
}

TEST(MazeReader, MatchGivesNothingForAChangedLayout) {
  const VisionVariables variables;
  const StubCalibrator calibrator;
  const MazeReader reader = reader_of(calibrator, variables);
  EXPECT_FALSE(reader.match(with_east_wall_switched(mazes()[3], 3, 3), mazes()));
}

TEST(MazeReader, TheSameLayoutNeedsTheSameWallsAndExitCell) {
  const MazeGrid& maze = mazes()[0];
  EXPECT_TRUE(is_same_layout(maze, maze));
  EXPECT_FALSE(is_same_layout(maze, with_east_wall_switched(maze, 3, 3)));
  Json fields = maze.to_json();
  fields["maze_id"] = "another-name";
  fields["start_cell"] = nullptr;
  EXPECT_TRUE(is_same_layout(maze, MazeGrid::from_json(fields)));  // the name and the start cell do not count
}

}  // namespace
}  // namespace ondos::vision::tests
