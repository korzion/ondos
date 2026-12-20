// Unit tests of load_vision_config (vision/tests/test_vision_config.py, with the same cases).
#include <gtest/gtest.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>

#include "ondos/json.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/config_file.h"
#include "ondos/vision/vision_config.h"
#include "temp_folder.h"

namespace ondos::vision::tests {
namespace {

constexpr double kCellCentre = 0.5;  // a cell centre is half a cell in from its corner (D4)

// The printed plate (mechanical design v4) has no room for markers outside the maze: each marker sits in a corner cell,
// which is walled off, front-left 0, front-right 1, back-right 2, back-left 3 (written out, not taken from the code).
const std::map<int, std::pair<int, int>> kCornerCellOfMarker = {{0, {0, 0}}, {1, {0, 7}}, {2, {7, 7}}, {3, {7, 0}}};

Json live_config_data() {
  std::ifstream input(ONDOS_VISION_CONFIG);
  return Json::parse(input);
}

// Writes the live configuration file, changed by change, into folder and returns its path.
std::filesystem::path write_modified_config(const TempFolder& folder, const std::function<void(Json&)>& change) {
  Json data = live_config_data();
  change(data);
  const std::filesystem::path path = folder.path() / "vision_config.json";
  std::ofstream(path) << data.dump();
  return path;
}

// The text of the ConfigError that loading path throws; fails the test when nothing is thrown.
std::string load_error(const std::filesystem::path& path) {
  try {
    load_vision_config(path);
  } catch (const ConfigError& error) {
    return error.what();
  }
  ADD_FAILURE() << "no ConfigError for " << path;
  return "";
}

TEST(VisionConfig, DefaultConfigLoads) {
  const VisionConfig config = load_vision_config(ONDOS_VISION_CONFIG);
  ASSERT_EQ(config.markers.size(), static_cast<std::size_t>(kMarkerCount));
  std::set<int> marker_ids;
  for (const MarkerConfig& marker : config.markers) {
    marker_ids.insert(marker.marker_id);
  }
  EXPECT_EQ(marker_ids, (std::set<int>{0, 1, 2, 3}));
  EXPECT_GT(config.plate_width_mm, 0.0);
  EXPECT_GT(config.frame_width_px, 0);
}

TEST(VisionConfig, MarkersLieInsideThePlate) {
  const VisionConfig config = load_vision_config(ONDOS_VISION_CONFIG);
  for (const MarkerConfig& marker : config.markers) {
    EXPECT_LT(std::abs(marker.centre_x_mm), config.plate_width_mm / 2);
    EXPECT_LT(std::abs(marker.centre_y_mm), config.plate_height_mm / 2);
  }
}

// 8 x 8 cells of 25 mm centred on the board origin, 2 mm walls, a 20 mm exit square (the printed plate).
TEST(VisionConfig, MazeGridIsTheTeamPlate) {
  const MazeGridConfig grid = load_vision_config(ONDOS_VISION_CONFIG).maze_grid;
  EXPECT_EQ(grid.rows, 8);
  EXPECT_EQ(grid.cols, 8);
  EXPECT_EQ(grid.cell_size_mm, 25.0);
  EXPECT_EQ(grid.origin_x_mm, -100.0);
  EXPECT_EQ(grid.origin_y_mm, -100.0);
  EXPECT_EQ(grid.wall_thickness_mm, 2.0);
  EXPECT_EQ(grid.exit_marker_side_mm, 20.0);
}

TEST(VisionConfig, MazeGridLiesInsideThePlate) {
  const VisionConfig config = load_vision_config(ONDOS_VISION_CONFIG);
  const MazeGridConfig& grid = config.maze_grid;
  const double far_x_mm = grid.origin_x_mm + grid.cols * grid.cell_size_mm;
  const double far_y_mm = grid.origin_y_mm + grid.rows * grid.cell_size_mm;
  EXPECT_LT(-config.plate_width_mm / 2, grid.origin_x_mm);
  EXPECT_LT(far_x_mm, config.plate_width_mm / 2);
  EXPECT_LT(-config.plate_height_mm / 2, grid.origin_y_mm);
  EXPECT_LT(far_y_mm, config.plate_height_mm / 2);
}

TEST(VisionConfig, EachMarkerSitsInTheMiddleOfItsCornerCellBetweenTheWalls) {
  const VisionConfig config = load_vision_config(ONDOS_VISION_CONFIG);
  const MazeGridConfig& grid = config.maze_grid;
  const double corridor_mm = grid.cell_size_mm - grid.wall_thickness_mm;
  for (const MarkerConfig& marker : config.markers) {
    const auto [row, col] = kCornerCellOfMarker.at(marker.marker_id);
    EXPECT_EQ(marker.centre_x_mm, grid.origin_x_mm + (col + kCellCentre) * grid.cell_size_mm);
    EXPECT_EQ(marker.centre_y_mm, grid.origin_y_mm + (row + kCellCentre) * grid.cell_size_mm);
    EXPECT_LT(config.marker_size_mm, corridor_mm);
  }
}

TEST(VisionConfig, SyntheticPlateLoads) {
  const VisionConfig config = load_vision_config(ONDOS_SYNTHETIC_PLATE_CONFIG);
  EXPECT_EQ(config.plate_width_mm, 300.0);
  EXPECT_EQ(config.maze_grid.exit_marker_side_mm, 15.0);
}

TEST(VisionConfig, BoardCalibratorTakesTheConfiguration) {
  const VisionConfig config = load_vision_config(ONDOS_VISION_CONFIG);
  const BoardCalibrator calibrator(config);
  EXPECT_FALSE(calibrator.is_calibrated());
}

TEST(VisionConfig, CommentsAreSkippedAtEveryLevel) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) {
    data["maze_grid"][std::string(kCommentKey)] = "the grid";
    data["markers"][0][std::string(kCommentKey)] = "a marker";
  });
  EXPECT_EQ(load_vision_config(path).maze_grid.rows, 8);
}

TEST(VisionConfig, WrongMazeGridIsAnError) {
  const std::map<std::string, std::function<void(Json&)>> changes = {
      {"rows", [](Json& data) { data["maze_grid"].erase("rows"); }},
      {"cell_size_mm", [](Json& data) { data["maze_grid"]["cell_size_mm"] = 0; }},
      {"cols", [](Json& data) { data["maze_grid"]["cols"] = 2.5; }},
      {"exit_size", [](Json& data) { data["maze_grid"]["exit_size"] = 15; }},
  };
  for (const auto& [field, change] : changes) {
    const TempFolder folder;
    EXPECT_NE(load_error(write_modified_config(folder, change)).find(field), std::string::npos) << field;
  }
}

TEST(VisionConfig, MissingFieldIsAnError) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) { data.erase("camera_index"); });
  EXPECT_NE(load_error(path).find("camera_index"), std::string::npos);
}

TEST(VisionConfig, UnknownFieldIsAnError) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) { data["camera_idx"] = 1; });
  EXPECT_NE(load_error(path).find("camera_idx"), std::string::npos);
}

TEST(VisionConfig, DuplicateMarkerIdsAreAnError) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) { data["markers"][1]["id"] = 0; });
  EXPECT_NE(load_error(path).find("unique"), std::string::npos);
}

TEST(VisionConfig, WrongNumberIsAnError) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) { data["plate_width_mm"] = -1; });
  EXPECT_NE(load_error(path).find("plate_width_mm"), std::string::npos);
}

TEST(VisionConfig, TrueIsNotANumber) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) { data["frame_width_px"] = true; });
  EXPECT_NE(load_error(path).find("frame_width_px"), std::string::npos);
}

TEST(VisionConfig, WholeNumberTooLargeForAnIntIsAnError) {
  const TempFolder folder;
  const auto path = write_modified_config(folder, [](Json& data) { data["camera_index"] = 4'294'967'296LL; });
  EXPECT_NE(load_error(path).find("camera_index"), std::string::npos);
}

TEST(VisionConfig, MissingFileIsAnError) {
  const TempFolder folder;
  EXPECT_NE(load_error(folder.path() / "nothing.json").find("not found"), std::string::npos);
}

TEST(VisionConfig, FileThatIsNotJsonIsAnError) {
  const TempFolder folder;
  const auto path = folder.path() / "vision_config.json";
  std::ofstream(path) << "{\"plate_width_mm\": 208,";
  EXPECT_NE(load_error(path).find("not valid JSON"), std::string::npos);
}

}  // namespace
}  // namespace ondos::vision::tests
