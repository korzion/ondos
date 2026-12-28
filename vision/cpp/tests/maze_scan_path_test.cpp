// Unit tests of MazeScanPath (#302): two scans, the match with the maze files and the maze_id rules (IF-04, 5.5),
// as vision/tests/test_maze_scan_path.py.
#include <gtest/gtest.h>

#include <ctime>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "maze_layouts.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/maze_reader.h"
#include "ondos/vision/maze_scan_path.h"
#include "ondos/vision/vision_variables.h"
#include "temp_folder.h"

namespace ondos::vision::tests {
namespace {

const std::string kScanIdAtClock = "scan-20261204-140500";

const std::vector<MazeGrid>& mazes() {
  static const std::vector<MazeGrid> all = all_mazes();
  return all;
}

// The local time 2026-12-04 14:05:00 as Unix time.
double clock_s() {
  std::tm local{};
  local.tm_year = 2026 - 1900;
  local.tm_mon = 12 - 1;
  local.tm_mday = 4;
  local.tm_hour = 14;
  local.tm_min = 5;
  local.tm_sec = 0;
  local.tm_isdst = -1;
  return static_cast<double>(std::mktime(&local));
}

// MazeReader keeps references to the variables and the calibrator: they live as long as the test program.
const VisionVariables& default_variables() {
  static const VisionVariables variables;
  return variables;
}

const StubCalibrator& calibrator() {
  static const StubCalibrator stub;
  return stub;
}

MazeScanPath new_path(const std::filesystem::path& maze_files_dir,
                      std::function<bool()> is_plate_level = [] { return true; }) {
  return MazeScanPath(MazeReader(kGrid, default_variables(), calibrator()), std::move(is_plate_level),
                      maze_files_dir, [] { return clock_s(); });
}

void save_files(const std::filesystem::path& folder, const std::vector<MazeGrid>& files) {
  for (const MazeGrid& maze : files) {
    maze.save(folder / (maze.maze_id() + ".json"));
  }
}

MazeGrid with_field(const MazeGrid& maze, const std::string& field, Json value) {
  Json fields = maze.to_json();
  fields[field] = std::move(value);
  return MazeGrid::from_json(fields);
}

MazeGrid with_one_wall_moved(const MazeGrid& maze, int row = 3, int col = 3) {
  Json walls = maze.to_json().at("walls");
  walls[row][col] = walls[row][col].get<int>() ^ kWallEast;
  walls[row][col + 1] = walls[row][col + 1].get<int>() ^ kWallWest;
  return with_field(maze, "walls", walls);
}

ScanOutcome scan_with_target(MazeScanPath& path, const cv::Mat& image, std::optional<Cell> target_cell) {
  path.start();
  EXPECT_FALSE(path.feed(image, target_cell));
  const std::optional<ScanOutcome> outcome = path.feed(image, target_cell);
  EXPECT_TRUE(outcome);
  return outcome.value_or(ScanOutcome{});
}

ScanOutcome scan_twice(MazeScanPath& path, const cv::Mat& first_image, const cv::Mat& second_image = cv::Mat()) {
  path.start();
  EXPECT_FALSE(path.feed(first_image));  // the first scan alone ends nothing
  const std::optional<ScanOutcome> outcome = path.feed(second_image.empty() ? first_image : second_image);
  EXPECT_TRUE(outcome);
  return outcome.value_or(ScanOutcome{});
}

cv::Mat exit_hidden_scene(const MazeGrid& maze) {
  SceneOptions options;
  options.ball_mm = maze.exit_mm();
  return scene(maze, options);
}

DifferingWall east_of(int row, int col) { return DifferingWall{Cell{row, col}, msg::WallSide::kE}; }

TEST(MazeScanPath, TwoEqualScansOfAFileMazeGiveTheFile) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_twice(path, scene(mazes()[2]));
  EXPECT_FALSE(outcome.reason);
  EXPECT_EQ(outcome.source, msg::MazeSource::kFileChecked);
  EXPECT_EQ(outcome.maze_match, mazes()[2].maze_id());
  ASSERT_TRUE(outcome.maze);
  EXPECT_EQ(outcome.maze->maze_id(), mazes()[2].maze_id());
  EXPECT_EQ(outcome.maze->start_cell(), mazes()[2].start_cell());  // from the file: there is no start marker
}

TEST(MazeScanPath, ALayoutThatMatchesNoFileGetsAScanId) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  const MazeGrid changed = with_one_wall_moved(mazes()[2]);
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_twice(path, scene(changed));
  EXPECT_EQ(outcome.source, msg::MazeSource::kScan);
  EXPECT_EQ(outcome.maze_match, kNoMazeMatch);
  ASSERT_TRUE(outcome.maze);
  EXPECT_EQ(outcome.maze->maze_id(), kScanIdAtClock);
  EXPECT_EQ(outcome.maze->to_json().at("walls").dump(), changed.to_json().at("walls").dump());
  EXPECT_FALSE(outcome.maze->start_cell());
}

TEST(MazeScanPath, WithoutMazeFilesEveryLayoutIsAScan) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_twice(path, scene(mazes()[0]));
  EXPECT_EQ(outcome.source, msg::MazeSource::kScan);
  ASSERT_TRUE(outcome.maze);
  EXPECT_EQ(outcome.maze->maze_id(), kScanIdAtClock);
}

TEST(MazeScanPath, AMissingMazeFilesFolderHasNoFiles) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path() / "missing");
  const ScanOutcome outcome = scan_twice(path, scene(mazes()[0]));
  EXPECT_EQ(outcome.source, msg::MazeSource::kScan);
}

TEST(MazeScanPath, TwoDifferentScansAreNotPublished) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_twice(path, scene(mazes()[0]), scene(with_one_wall_moved(mazes()[0])));
  EXPECT_FALSE(outcome.maze);
  EXPECT_EQ(outcome.reason, msg::EditReason::kScanDiffers);
}

TEST(MazeScanPath, AFailedFirstScanEndsThePathWithItsReason) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  path.start();
  const std::optional<ScanOutcome> outcome = path.feed(exit_hidden_scene(mazes()[0]));
  ASSERT_TRUE(outcome);
  EXPECT_FALSE(outcome->maze);
  EXPECT_EQ(outcome->reason, msg::EditReason::kExitHidden);
  EXPECT_FALSE(path.is_running());
}

TEST(MazeScanPath, AFailedSecondScanEndsThePathWithItsReason) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  path.start();
  EXPECT_FALSE(path.feed(scene(mazes()[0])));
  const std::optional<ScanOutcome> outcome = path.feed(exit_hidden_scene(mazes()[0]));
  ASSERT_TRUE(outcome);
  EXPECT_FALSE(outcome->maze);
  EXPECT_EQ(outcome->reason, msg::EditReason::kExitHidden);
  EXPECT_FALSE(path.is_running());
}

TEST(MazeScanPath, APlateThatIsNotLevelIsNotScanned) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path(), [] { return false; });
  path.start();
  const std::optional<ScanOutcome> outcome = path.feed(scene(mazes()[0]));
  ASSERT_TRUE(outcome);
  EXPECT_FALSE(outcome->maze);
  EXPECT_EQ(outcome->reason, msg::EditReason::kPlateNotLevel);
}

TEST(MazeScanPath, AnUnchangedLayoutKeepsItsMazeId) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome first = scan_twice(path, scene(mazes()[0]));
  const ScanOutcome later = scan_twice(path, scene(mazes()[0]));
  ASSERT_TRUE(first.maze && later.maze && path.current_maze());
  EXPECT_EQ(later.maze->maze_id(), first.maze->maze_id());
  EXPECT_EQ(path.current_maze()->maze_id(), first.maze->maze_id());
}

TEST(MazeScanPath, EveryChangedLayoutGetsANewIdAlsoInTheSameSecond) {
  // IF-04: a confirmed changed layout gets a new immutable maze_id, also when it is an earlier layout again.
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  std::vector<std::string> ids;
  for (const MazeGrid& layout : {mazes()[0], with_one_wall_moved(mazes()[0]), mazes()[0]}) {
    const ScanOutcome outcome = scan_twice(path, scene(layout));
    ASSERT_TRUE(outcome.maze);
    ids.push_back(outcome.maze->maze_id());
  }
  EXPECT_EQ(ids, (std::vector<std::string>{kScanIdAtClock, kScanIdAtClock + "-2", kScanIdAtClock + "-3"}));
}

TEST(MazeScanPath, ACancelledScanEndsWithoutAnOutcomeAndStartsAgainFromTheFirstScan) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  path.start();
  EXPECT_FALSE(path.feed(scene(mazes()[0])));  // the first of two scans
  path.cancel();
  EXPECT_FALSE(path.is_running());
  EXPECT_FALSE(path.feed(scene(mazes()[0])));
  const ScanOutcome outcome = scan_twice(path, scene(mazes()[0]));  // start() again: two new scans are needed
  EXPECT_TRUE(outcome.maze);
}

TEST(MazeScanPath, FeedWithoutStartDoesNothing) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  EXPECT_FALSE(path.feed(scene(mazes()[0])));
  EXPECT_FALSE(path.is_running());
}

TEST(MazeScanPath, UnreadableAndInvalidMazeFilesAreSkipped) {
  const TempFolder folder;
  save_files(folder.path(), {mazes()[0], mazes()[1]});
  std::ofstream(folder.path() / "broken.json") << "{ not json";
  Json walls = mazes()[2].to_json().at("walls");
  walls[0][0] = walls[0][0].get<int>() & ~kWallSouth;  // the outer border of cell (0, 0) is open: not a valid maze
  Json open_border = mazes()[2].to_json();
  open_border["maze_id"] = "open-border";
  open_border["walls"] = walls;
  std::ofstream(folder.path() / "open-border.json") << open_border.dump();

  const MazeFiles loaded = load_maze_files(folder.path());
  ASSERT_EQ(loaded.mazes.size(), 2U);
  EXPECT_EQ(loaded.mazes[0].maze_id(), mazes()[0].maze_id());
  EXPECT_EQ(loaded.mazes[1].maze_id(), mazes()[1].maze_id());
  ASSERT_EQ(loaded.warnings.size(), 2U);
  EXPECT_NE(loaded.warnings[0].find("broken.json"), std::string::npos);
  EXPECT_NE(loaded.warnings[1].find("open-border.json"), std::string::npos);
}

// ------------------------------------------------------------ with a selected target (#308)
const Cell kTarget{4, 4};
const Cell kOtherTarget{2, 5};

TEST(MazeScanPath, WithAVisibleMarkerTheTargetIsKeptAndTheExitIsTheMarker) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_with_target(path, scene(mazes()[0]), kTarget);
  ASSERT_TRUE(outcome.maze);
  EXPECT_EQ(outcome.target_cell, kTarget);
  EXPECT_TRUE(outcome.is_exit_marker_found);
  EXPECT_EQ(outcome.maze->exit_cell(), mazes()[0].exit_cell());
}

TEST(MazeScanPath, WithoutTheMarkerTheSameWallsStillGiveTheFileWithTheTargetAsTheExit) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_with_target(path, exit_hidden_scene(mazes()[0]), kTarget);
  ASSERT_TRUE(outcome.maze);
  EXPECT_EQ(outcome.source, msg::MazeSource::kFileChecked);
  EXPECT_EQ(outcome.maze->maze_id(), mazes()[0].maze_id());
  EXPECT_EQ(outcome.maze->start_cell(), mazes()[0].start_cell());
  EXPECT_EQ(outcome.maze->exit_cell(), kTarget);
  EXPECT_TRUE(outcome.maze->validate());
  EXPECT_EQ(outcome.target_cell, kTarget);
  EXPECT_FALSE(outcome.is_exit_marker_found);
}

TEST(MazeScanPath, UnchangedWallsKeepTheScanIdWithoutTheMarkerAndForAnotherTarget) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  std::vector<std::string> ids;
  ids.push_back(scan_with_target(path, scene(mazes()[0]), std::nullopt).maze.value().maze_id());
  ids.push_back(scan_with_target(path, exit_hidden_scene(mazes()[0]), kTarget).maze.value().maze_id());
  ids.push_back(scan_with_target(path, exit_hidden_scene(mazes()[0]), kOtherTarget).maze.value().maze_id());
  ids.push_back(scan_with_target(path, scene(mazes()[0]), kOtherTarget).maze.value().maze_id());
  EXPECT_EQ(ids, std::vector<std::string>(4, kScanIdAtClock));
}

TEST(MazeScanPath, AMovedWallIsMarkedAlsoWithoutTheMarker) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_with_target(path, exit_hidden_scene(with_one_wall_moved(mazes()[2])), kTarget);
  EXPECT_EQ(outcome.source, msg::MazeSource::kScan);
  EXPECT_EQ(outcome.differing_walls, std::vector<DifferingWall>{east_of(3, 3)});
}

TEST(MazeScanPath, ATargetOnTheCellOfTheFoundMarkerIsTheMarkerAgain) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  EXPECT_FALSE(scan_with_target(path, scene(mazes()[0]), mazes()[0].exit_cell()).target_cell);
  // Without the marker the exit cell is the target itself: null would lose it.
  EXPECT_EQ(scan_with_target(path, exit_hidden_scene(mazes()[0]), mazes()[0].exit_cell()).target_cell,
            mazes()[0].exit_cell());
}

TEST(MazeScanPath, ATargetOnTheStartCellIsDroppedAndNeedsTheMarker) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  const std::optional<Cell> start_cell = mazes()[0].start_cell();
  ASSERT_TRUE(start_cell);
  const ScanOutcome with_marker = scan_with_target(path, scene(mazes()[0]), start_cell);
  ASSERT_TRUE(with_marker.maze);
  EXPECT_FALSE(with_marker.target_cell);
  EXPECT_EQ(with_marker.maze->start_cell(), start_cell);
  const ScanOutcome without_marker = scan_with_target(path, exit_hidden_scene(mazes()[0]), start_cell);
  EXPECT_FALSE(without_marker.maze);
  EXPECT_FALSE(without_marker.target_cell);
  EXPECT_EQ(without_marker.reason, msg::EditReason::kExitHidden);
}

TEST(MazeScanPath, AFailedScanKeepsTheTarget) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path(), [] { return false; });
  path.start();
  const std::optional<ScanOutcome> outcome = path.feed(scene(mazes()[0]), kTarget);
  ASSERT_TRUE(outcome);
  EXPECT_EQ(outcome->reason, msg::EditReason::kPlateNotLevel);
  EXPECT_EQ(outcome->target_cell, kTarget);
}

// ------------------------------------------------------------ differing walls (#52)
TEST(MazeScanPath, AScanWithOneMovedWallNamesThatWallAgainstItsFile) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  const ScanOutcome outcome = scan_twice(path, scene(with_one_wall_moved(mazes()[2], 3, 3)));
  EXPECT_EQ(outcome.source, msg::MazeSource::kScan);
  EXPECT_EQ(outcome.differing_walls, std::vector<DifferingWall>{east_of(3, 3)});
}

TEST(MazeScanPath, AScanThatMatchesItsFileHasNoDifferingWalls) {
  const TempFolder folder;
  save_files(folder.path(), mazes());
  MazeScanPath path = new_path(folder.path());
  EXPECT_TRUE(scan_twice(path, scene(mazes()[2])).differing_walls.empty());
}

TEST(MazeScanPath, WithoutMazeFilesThereAreNoDifferingWalls) {
  const TempFolder folder;
  MazeScanPath path = new_path(folder.path());
  EXPECT_TRUE(scan_twice(path, scene(with_one_wall_moved(mazes()[0]))).differing_walls.empty());
}

TEST(MazeScanPath, DifferingWallsNamesEachInnerEdgeOnceByItsNOrESide) {
  const MazeGrid moved_twice = with_one_wall_moved(with_one_wall_moved(mazes()[0], 1, 1), 5, 2);
  const std::vector<DifferingWall> expected{east_of(1, 1), east_of(5, 2)};
  EXPECT_EQ(differing_walls(mazes()[0], moved_twice), expected);
  EXPECT_EQ(differing_walls(moved_twice, mazes()[0]), expected);
}

TEST(MazeScanPath, DifferingWallsNamesAWallBetweenRowsByItsNSide) {
  Json walls = mazes()[0].to_json().at("walls");
  walls[2][4] = walls[2][4].get<int>() ^ kWallNorth;
  walls[3][4] = walls[3][4].get<int>() ^ kWallSouth;
  const MazeGrid moved = with_field(mazes()[0], "walls", walls);
  EXPECT_EQ(differing_walls(mazes()[0], moved),
            (std::vector<DifferingWall>{DifferingWall{Cell{2, 4}, msg::WallSide::kN}}));
}

TEST(MazeScanPath, TheNearestFileIsTaken) {
  EXPECT_EQ(nearest_file_differences(with_one_wall_moved(mazes()[4]), mazes()),
            std::vector<DifferingWall>{east_of(3, 3)});
}

TEST(MazeScanPath, ALayoutFarFromEveryFileIsAnotherMazeWithoutMarkedWalls) {
  // The team mazes differ from each other by 40 walls or more.
  const std::vector<MazeGrid> others(mazes().begin() + 1, mazes().end());
  for (const MazeGrid& other : others) {
    EXPECT_GT(differing_walls(mazes()[0], other).size(), kMaxMarkedDifferences) << other.maze_id();
  }
  EXPECT_TRUE(nearest_file_differences(mazes()[0], others).empty());
}

TEST(MazeScanPath, AFileWithAnotherExitCellIsNotTheNearest) {
  Json fields = mazes()[0].to_json();
  fields["maze_id"] = "other-exit";
  fields["exit_cell"] = Json{{"row", 7}, {"col", 7}};
  const MazeGrid other_exit = MazeGrid::from_json(fields);
  EXPECT_TRUE(nearest_file_differences(with_one_wall_moved(mazes()[0]), {other_exit}).empty());
}

}  // namespace
}  // namespace ondos::vision::tests
