// Comparison test of load_vision_config (#300, CONTRIBUTING, C++ port).
//
// The Python load_vision_config read every configuration file of golden/vision_config/python_config_golden.json (see
// the README next to it) and saved what it loaded or the text of its ConfigError. The C++ version reads the same files
// and must load the same values, or fail on the same field.
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <string>

#include "ondos/json.h"
#include "ondos/vision/config_file.h"
#include "ondos/vision/vision_config.h"
#include "temp_folder.h"

namespace ondos::vision::tests {
namespace {

constexpr std::size_t kCaseCount = 121;   // as in the README: a golden file cut short must not pass
constexpr std::size_t kErrorCount = 100;  // of them, the cases Python refused

const Json& golden_cases() {
  static const Json cases = [] {
    std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/vision_config/python_config_golden.json");
    return Json::parse(input).at("cases");
  }();
  return cases;
}

// Writes the file of the case into folder (nothing for the missing-file case) and returns its path.
std::filesystem::path write_case_file(const Json& golden_case, const TempFolder& folder) {
  const std::filesystem::path path = folder.path() / "vision_config.json";
  if (golden_case.contains("file")) {
    std::ofstream(path) << golden_case.at("file").dump();
  } else if (golden_case.contains("text")) {
    std::ofstream(path) << golden_case.at("text").get<std::string>();
  }
  return path;
}

void expect_same_config(const VisionConfig& config, const Json& python, const std::string& name) {
  EXPECT_EQ(config.plate_width_mm, python.at("plate_width_mm").get<double>()) << name;
  EXPECT_EQ(config.plate_height_mm, python.at("plate_height_mm").get<double>()) << name;
  EXPECT_EQ(config.marker_dictionary, python.at("marker_dictionary").get<std::string>()) << name;
  EXPECT_EQ(config.marker_size_mm, python.at("marker_size_mm").get<double>()) << name;
  EXPECT_EQ(config.camera_index, python.at("camera_index").get<int>()) << name;
  EXPECT_EQ(config.frame_width_px, python.at("frame_width_px").get<int>()) << name;
  EXPECT_EQ(config.frame_height_px, python.at("frame_height_px").get<int>()) << name;
  EXPECT_EQ(config.camera_fps_hz, python.at("camera_fps_hz").get<double>()) << name;
  const Json& markers = python.at("markers");
  ASSERT_EQ(config.markers.size(), markers.size()) << name;
  for (std::size_t i = 0; i < markers.size(); ++i) {
    EXPECT_EQ(config.markers[i].marker_id, markers[i].at("marker_id").get<int>()) << name;
    EXPECT_EQ(config.markers[i].centre_x_mm, markers[i].at("centre_x_mm").get<double>()) << name;
    EXPECT_EQ(config.markers[i].centre_y_mm, markers[i].at("centre_y_mm").get<double>()) << name;
  }
  const Json& grid = python.at("maze_grid");
  EXPECT_EQ(config.maze_grid.rows, grid.at("rows").get<int>()) << name;
  EXPECT_EQ(config.maze_grid.cols, grid.at("cols").get<int>()) << name;
  EXPECT_EQ(config.maze_grid.cell_size_mm, grid.at("cell_size_mm").get<double>()) << name;
  EXPECT_EQ(config.maze_grid.origin_x_mm, grid.at("origin_x_mm").get<double>()) << name;
  EXPECT_EQ(config.maze_grid.origin_y_mm, grid.at("origin_y_mm").get<double>()) << name;
  EXPECT_EQ(config.maze_grid.wall_thickness_mm, grid.at("wall_thickness_mm").get<double>()) << name;
  EXPECT_EQ(config.maze_grid.wall_height_mm, grid.at("wall_height_mm").get<double>()) << name;
  EXPECT_EQ(config.maze_grid.exit_marker_side_mm, grid.at("exit_marker_side_mm").get<double>()) << name;
}

// Both errors name the field (or the problem) the case broke: error_names, written by the generator.
void expect_same_error(const std::filesystem::path& path, const Json& golden_case, const std::string& name) {
  const std::string error_names = golden_case.at("error_names").get<std::string>();
  const std::string python_error = golden_case.at("python").at("error").get<std::string>();
  ASSERT_NE(python_error.find(error_names), std::string::npos) << name;  // the golden data itself
  try {
    load_vision_config(path);
    ADD_FAILURE() << name << ": Python refused it (" << python_error << "), C++ loaded it";
  } catch (const ConfigError& error) {
    EXPECT_NE(std::string(error.what()).find(error_names), std::string::npos)
        << name << ": C++ says \"" << error.what() << "\", Python said \"" << python_error << "\"";
  }
}

TEST(VisionConfigComparison, GoldenDataIsComplete) {
  std::size_t error_count = 0;
  for (const Json& golden_case : golden_cases()) {
    error_count += golden_case.at("python").contains("error") ? 1 : 0;
  }
  EXPECT_EQ(golden_cases().size(), kCaseCount);
  EXPECT_EQ(error_count, kErrorCount);
}

TEST(VisionConfigComparison, SameValuesOrSameErrorAsPython) {
  for (const Json& golden_case : golden_cases()) {
    const std::string name = golden_case.at("name").get<std::string>();
    const TempFolder folder;
    const std::filesystem::path path = write_case_file(golden_case, folder);
    const Json& python = golden_case.at("python");
    if (python.contains("error")) {
      expect_same_error(path, golden_case, name);
      continue;
    }
    try {
      expect_same_config(load_vision_config(path), python.at("config"), name);
    } catch (const ConfigError& error) {
      ADD_FAILURE() << name << ": Python loaded it, C++ says \"" << error.what() << "\"";
    }
  }
}

}  // namespace
}  // namespace ondos::vision::tests
