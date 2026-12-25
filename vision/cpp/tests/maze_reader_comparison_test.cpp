// Comparison test of MazeReader and MazeScanPath (#302, CONTRIBUTING, C++ port).
//
// The Python MazeReader scanned the images of golden/maze_reader/ with a stub calibrator, and the Python MazeScanPath
// ran the steps of a few scenarios on them (see the README next to them). The C++ classes read the same images and
// must give the same mazes, failure reasons, matches and scan outcomes.
#include <gtest/gtest.h>

#include <cstddef>
#include <ctime>
#include <fstream>
#include <map>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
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

// The exit centre comes from the image moments: the same pixels on both sides, summed in the same order.
constexpr double kExitCentreToleranceMm = 1e-9;
// The cases of the README, so a golden file that was cut short cannot pass.
constexpr std::size_t kReaderCaseCount = 85;
constexpr std::size_t kScenarioCount = 3;

std::string golden_path(const std::string& name) {
  return std::string(ONDOS_VISION_GOLDEN_DIR) + "/maze_reader/" + name;
}

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_maze_reader_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

const cv::Mat& image(const std::string& name) {
  static std::map<std::string, cv::Mat> images;
  auto found = images.find(name);
  if (found == images.end()) {
    found = images.emplace(name, cv::imread(golden_path(name + ".png"), cv::IMREAD_COLOR)).first;
  }
  return found->second;
}

std::string text_or_null(const std::optional<msg::EditReason>& reason) {
  return reason ? std::string(msg::to_string(*reason)) : "null";
}

std::string text_or_null(const Json& value) { return value.is_null() ? "null" : value.get<std::string>(); }

void expect_same_maze(const std::optional<MazeGrid>& actual, const Json& expected, const std::string& where) {
  if (expected.is_null()) {
    EXPECT_FALSE(actual) << where;
    return;
  }
  ASSERT_TRUE(actual) << where;
  const Json fields = actual->to_json();
  for (auto field = expected.begin(); field != expected.end(); ++field) {
    const std::string& name = field.key();
    const Json& value = field.value();
    ASSERT_TRUE(fields.contains(name)) << where << ": " << name;
    if (name == "exit_x_mm" || name == "exit_y_mm") {
      EXPECT_NEAR(fields.at(name).get<double>(), value.get<double>(), kExitCentreToleranceMm) << where << ": " << name;
    } else {
      EXPECT_TRUE(fields.at(name) == value) << where << ": " << name << " " << fields.at(name).dump();
    }
  }
  EXPECT_EQ(fields.size(), expected.size()) << where;
}

std::vector<MazeGrid> golden_mazes() {
  std::vector<MazeGrid> mazes;
  for (const Json& maze : golden().at("mazes")) {
    mazes.push_back(MazeGrid::from_json(maze));
  }
  return mazes;
}

TEST(MazeReaderComparison, TheGoldenFileHasEveryCase) {
  EXPECT_EQ(golden().at("reader_cases").size(), kReaderCaseCount);
  EXPECT_EQ(golden().at("scan_path_scenarios").size(), kScenarioCount);
  for (const Json& name : golden().at("images")) {
    EXPECT_FALSE(image(name.get<std::string>()).empty()) << name;
  }
}

TEST(MazeReaderComparison, SameScansReasonsAndMatchesAsPython) {
  const std::vector<MazeGrid> files = golden_mazes();
  for (const Json& reader_case : golden().at("reader_cases")) {
    const std::string where = reader_case.at("image").get<std::string>() + " at " +
                              reader_case.at("camera_height_mm").dump() + " mm, calibrated " +
                              reader_case.at("is_calibrated").dump();
    VisionVariables variables;
    ASSERT_FALSE(variables.apply({{"ball_diameter_mm", reader_case.at("ball_diameter_mm")}}).is_rejected()) << where;
    const Json& height = reader_case.at("camera_height_mm");
    const StubCalibrator calibrator(reader_case.at("is_calibrated").get<bool>(),
                                    height.is_null() ? std::nullopt : std::optional<double>(height.get<double>()));
    MazeReader reader(kGrid, variables, calibrator);

    const std::optional<MazeGrid> scanned = reader.scan(image(reader_case.at("image").get<std::string>()));
    expect_same_maze(scanned, reader_case.at("maze"), where);
    EXPECT_EQ(text_or_null(reader.last_failure_reason()), text_or_null(reader_case.at("reason"))) << where;
    if (scanned) {
      const std::optional<MazeGrid> matched = reader.match(*scanned, files);
      EXPECT_EQ(matched ? matched->maze_id() : "null", text_or_null(reader_case.at("match"))) << where;
    }
  }
}

double local_clock_s(const Json& local_time) {
  std::tm local{};
  local.tm_year = local_time[0].get<int>() - 1900;
  local.tm_mon = local_time[1].get<int>() - 1;
  local.tm_mday = local_time[2].get<int>();
  local.tm_hour = local_time[3].get<int>();
  local.tm_min = local_time[4].get<int>();
  local.tm_sec = local_time[5].get<int>();
  local.tm_isdst = -1;
  return static_cast<double>(std::mktime(&local));
}

Json differing_walls_json(const std::vector<DifferingWall>& walls) {
  Json list = Json::array();
  for (const DifferingWall& wall : walls) {
    list.push_back(Json::array({Json::array({wall.cell.row, wall.cell.col}), std::string(msg::to_string(wall.side))}));
  }
  return list;
}

void expect_same_outcome(const std::optional<ScanOutcome>& actual, const Json& expected, const std::string& where) {
  if (expected.is_null()) {
    EXPECT_FALSE(actual) << where;
    return;
  }
  ASSERT_TRUE(actual) << where;
  expect_same_maze(actual->maze, expected.at("maze"), where);
  EXPECT_EQ(actual->source ? std::string(msg::to_string(*actual->source)) : "null", text_or_null(expected.at("source")))
      << where;
  EXPECT_EQ(actual->maze_match, expected.at("maze_match").get<std::string>()) << where;
  EXPECT_EQ(text_or_null(actual->reason), text_or_null(expected.at("reason"))) << where;
  EXPECT_EQ(differing_walls_json(actual->differing_walls).dump(), expected.at("differing_walls").dump()) << where;
}

TEST(MazeReaderComparison, SameScanPathOutcomesAsPythonStepByStep) {
  const std::vector<MazeGrid> mazes = golden_mazes();
  const double clock_s = local_clock_s(golden().at("clock_local_time"));
  const VisionVariables variables;
  const StubCalibrator calibrator;
  std::size_t scenario_index = 0;
  for (const Json& scenario : golden().at("scan_path_scenarios")) {
    const TempFolder folder;
    for (const Json& maze_id : scenario.at("maze_files")) {
      for (const MazeGrid& maze : mazes) {
        if (maze.maze_id() == maze_id.get<std::string>()) {
          maze.save(folder.path() / (maze.maze_id() + ".json"));
        }
      }
    }
    const bool is_plate_level = scenario.at("is_plate_level").get<bool>();
    MazeScanPath path(MazeReader(kGrid, variables, calibrator), [is_plate_level] { return is_plate_level; },
                      folder.path(), [clock_s] { return clock_s; });
    const Json& steps = scenario.at("steps");
    ASSERT_EQ(steps.size(), scenario.at("results").size());
    for (std::size_t i = 0; i < steps.size(); ++i) {
      const std::string where = "scenario " + std::to_string(scenario_index) + ", step " + std::to_string(i);
      const std::string action = steps[i][0].get<std::string>();
      std::optional<ScanOutcome> outcome;
      if (action == "start") {
        path.start();
      } else if (action == "cancel") {
        path.cancel();
      } else {
        outcome = path.feed(image(steps[i][1].get<std::string>()));
      }
      expect_same_outcome(outcome, scenario.at("results")[i], where);
    }
    EXPECT_EQ(path.is_running(), scenario.at("is_running").get<bool>());
    ++scenario_index;
  }
}

}  // namespace
}  // namespace ondos::vision::tests
