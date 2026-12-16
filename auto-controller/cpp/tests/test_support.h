// Shared test fixtures and recording line builders for auto-controller/cpp tests.
#pragma once

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <sstream>
#include <string>
#include <vector>

#include "ondos/auto_controller/recording_reader.h"
#include "ondos/cell.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::auto_controller::testing {

constexpr double kBaseTimeS = 1764849600.0;
constexpr double kStepS = 0.02;
constexpr double kRouteDelayS = 0.001;
constexpr double kCommandDelayS = 0.005;
constexpr char kTestGameId[] = "20261204-140500";
constexpr char kTestMazeId[] = "demo";

class RecordingFixtureFiles : public ::testing::Test {
 protected:
  void SetUp() override {
    const auto* info = ::testing::UnitTest::GetInstance()->current_test_info();
    folder_ = std::filesystem::temp_directory_path() /
              (std::string("ondos_ac_") + std::to_string(std::random_device{}()) + "_" +
               info->test_suite_name() + "_" + info->name());
    std::filesystem::remove_all(folder_);
    std::filesystem::create_directories(folder_);
  }

  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  [[nodiscard]] std::filesystem::path write_lines(const std::string& name,
                                                  const std::vector<std::string>& lines) const {
    std::ostringstream oss;
    for (const std::string& line : lines) {
      oss << line << '\n';
    }
    const std::filesystem::path path = folder_ / name;
    std::ofstream(path, std::ios::binary) << oss.str();
    return path;
  }

  [[nodiscard]] std::filesystem::path write_text(const std::string& name, const std::string& text) const {
    const std::filesystem::path path = folder_ / name;
    std::ofstream(path, std::ios::binary) << text;
    return path;
  }

  std::filesystem::path folder_;
};

inline std::string line_json(double t_recv_s, std::string_view topic, const Json& msg) {
  return Json{{"t_recv_s", t_recv_s}, {"topic", std::string(topic)}, {"msg", msg}}.dump();
}

inline Json target_cell_json(std::optional<Cell> cell) {
  if (!cell.has_value()) {
    return Json(nullptr);
  }
  return Json{{"row", cell->row}, {"col", cell->col}};
}

inline std::vector<std::string> context_lines(double t_s, std::optional<Cell> target_cell = std::nullopt,
                                              bool include_target_cell = false) {
  Json maze = {
      {"timestamp_s", t_s},
      {"seq", 1},
      {"version", 1},
      {"writer", "vision"},
      {"maze_id", kTestMazeId},
      {"source", "file_checked"},
      {"cell_size_mm", 40.0},
      {"rows", 2},
      {"cols", 2},
      {"origin_x_mm", -40.0},
      {"origin_y_mm", -40.0},
      {"walls", Json::array({Json::array({14, 14}), Json::array({9, 3})})},
      {"wall_thickness_mm", 4.0},
      {"wall_height_mm", 10.0},
      {"start_cell", Json{{"row", 0}, {"col", 0}}},
      {"exit_cell", Json{{"row", 0}, {"col", 1}}},
      {"exit_x_mm", 20.0},
      {"exit_y_mm", -20.0},
      {"exit_radius_mm", 8.0},
      {"ball_diameter_mm", 12.0},
  };
  Json dmap = {
      {"timestamp_s", t_s},
      {"seq", 1},
      {"version", 1},
      {"writer", "vision"},
      {"maze_id", kTestMazeId},
      {"rows", 2},
      {"cols", 2},
      {"steps", Json::array({Json::array({3, 0}), Json::array({2, 1})})},
  };
  if (include_target_cell) {
    maze["target_cell"] = target_cell_json(target_cell);
    dmap["target_cell"] = target_cell_json(target_cell);
  }
  const Json game = {
      {"timestamp_s", t_s},
      {"seq", 1},
      {"version", 1},
      {"writer", "game_manager"},
      {"state", "playing"},
      {"mode", "simple"},
      {"game_id", kTestGameId},
      {"maze_id", kTestMazeId},
      {"elapsed_s", 0.1},
      {"cell", Json{{"row", 0}, {"col", 0}}},
      {"distance_to_exit_cells", 3},
      {"progress_pct", 0.0},
      {"result", "none"},
  };
  const std::string header = Json{
      {"type", "header"},
      {"format_version", kRecordingFormatVersion},
      {"game_id", kTestGameId},
      {"maze_id", kTestMazeId},
      {"mode", "simple"},
      {"start_time_s", t_s},
      {"git_commit", nullptr},
  }
                                 .dump();
  return {
      header,
      line_json(t_s, topics::kVisionMaze, maze),
      line_json(t_s, topics::kPlanDistanceMap, dmap),
      line_json(t_s, topics::kGameState, game),
  };
}

inline std::string platform_line(double t_s, int seq, bool is_e_stop = false, const std::string& fault = "none",
                                 const std::string& source = "simple") {
  return line_json(t_s, topics::kPlatformState,
                   Json{
                       {"timestamp_s", t_s},
                       {"seq", seq},
                       {"version", 1},
                       {"writer", "bridge"},
                       {"tilt_x_deg", 1.0},
                       {"tilt_y_deg", -1.0},
                       {"applied_tilt_x_deg", 1.0},
                       {"applied_tilt_y_deg", -1.0},
                       {"source", source},
                       {"mode", "simple"},
                       {"mode_button_presses", 0},
                       {"is_e_stop", is_e_stop},
                       {"is_laptop_connected", true},
                       {"is_glove_connected", false},
                       {"fault", fault},
                   });
}

inline std::vector<std::string> ball_and_route_lines(double t_s, int seq, bool visible = true,
                                                     const std::string& route_status = "valid",
                                                     std::optional<Cell> target_cell = std::nullopt,
                                                     bool include_target_cell = false) {
  const Json ball = {
      {"timestamp_s", t_s},
      {"seq", seq},
      {"version", 1},
      {"writer", "vision"},
      {"x_mm", -18.0},
      {"y_mm", -15.0},
      {"vx_mm_s", 2.0},
      {"vy_mm_s", 0.0},
      {"is_visible", visible},
      {"is_predicted", false},
      {"is_on_exit", false},
      {"frame_age_ms", 15.0},
      {"meas_x_mm", visible ? Json(-18.0) : Json(nullptr)},
      {"meas_y_mm", visible ? Json(-15.0) : Json(nullptr)},
  };
  Json route = {
      {"timestamp_s", t_s},
      {"seq", seq},
      {"version", 1},
      {"writer", "vision"},
      {"maze_id", kTestMazeId},
      {"ball_seq", seq},
      {"status", route_status},
      {"ball_cell", Json{{"row", 0}, {"col", 0}}},
      {"target_points_mm", route_status == "valid" ? Json::array({Json::array({-20.0, 20.0})}) : Json::array()},
      {"distance_to_exit_cells", route_status == "valid" ? Json(3) : Json(nullptr)},
  };
  if (include_target_cell) {
    route["target_cell"] = target_cell_json(target_cell);
  }
  return {
      line_json(t_s, topics::kVisionBall, ball),
      line_json(t_s + kRouteDelayS, topics::kPlanRoute, route),
  };
}

inline std::string command_line(double t_s, int ball_seq, double tilt_x_deg, double tilt_y_deg) {
  return line_json(t_s, topics::kControlTargetTilt,
                   Json{
                       {"timestamp_s", t_s},
                       {"seq", ball_seq},
                       {"version", 1},
                       {"writer", "auto_controller"},
                       {"target_tilt_x_deg", tilt_x_deg},
                       {"target_tilt_y_deg", tilt_y_deg},
                       {"ball_seq", ball_seq},
                       {"maze_id", kTestMazeId},
                   });
}

inline void append_lines(std::vector<std::string>& dst, const std::vector<std::string>& src) {
  dst.insert(dst.end(), src.begin(), src.end());
}

}  // namespace ondos::auto_controller::testing
