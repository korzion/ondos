// Comparison test of the PathPlanner port (CONTRIBUTING, C++ port).
//
// The Python PathPlanner (vision/path_planner.py) was given the sequences of calls of
// golden/path_planner/python_path_planner_golden.json: build with valid mazes and mazes that are not valid, route
// with visible, predicted and lost balls, and invalidate. Its answers are saved there (see
// golden/path_planner/README.md). The C++ planner gets the same calls and must give the same distance maps, routes
// and maze_id.
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/path_planner.h"

namespace ondos::vision {
namespace {

const Json& python_golden() {
  static const Json golden = [] {
    std::ifstream input(std::filesystem::path(ONDOS_VISION_GOLDEN_DIR) / "path_planner" /
                            "python_path_planner_golden.json",
                        std::ios::binary);
    return Json::parse(input);
  }();
  return golden;
}

std::optional<double> measurement(const Json& value) {
  return value.is_null() ? std::nullopt : std::optional<double>(value.get<double>());
}

// The values of a ball in the order of ball_fields.
BallState ball_from(const Json& values) {
  BallState ball;
  ball.x_mm = values.at(0).get<double>();
  ball.y_mm = values.at(1).get<double>();
  ball.vx_mm_s = values.at(2).get<double>();
  ball.vy_mm_s = values.at(3).get<double>();
  ball.is_visible = values.at(4).get<bool>();
  ball.is_predicted = values.at(5).get<bool>();
  ball.meas_x_mm = measurement(values.at(6));
  ball.meas_y_mm = measurement(values.at(7));
  return ball;
}

Json optional_json(const std::optional<DistanceMap>& steps) { return steps ? Json(*steps) : Json(nullptr); }

Json optional_json(const std::optional<std::string>& text) { return text ? Json(*text) : Json(nullptr); }

// A route as the golden file writes it: [status, ball_cell, target_points_mm, distance_to_exit_cells].
Json route_json(const Route& route) {
  Json points = Json::array();
  for (const BoardPoint& point : route.target_points_mm) {
    points.push_back({point.x_mm, point.y_mm});
  }
  return Json::array({std::string(to_string(route.status)),
                      route.ball_cell ? Json::array({route.ball_cell->row, route.ball_cell->col}) : Json(nullptr),
                      points,
                      route.distance_to_exit_cells ? Json(*route.distance_to_exit_cells) : Json(nullptr)});
}

TEST(PathPlannerComparison, GoldenFileNamesTheFieldsOfBallState) {
  EXPECT_EQ(python_golden().at("ball_fields"),
            Json({"x_mm", "y_mm", "vx_mm_s", "vy_mm_s", "is_visible", "is_predicted", "meas_x_mm", "meas_y_mm"}));
}

TEST(PathPlannerComparison, SameAnswersAsThePythonPlanner) {
  const Json& mazes = python_golden().at("mazes");
  int compared_builds = 0;
  int compared_routes = 0;
  for (const Json& sequence : python_golden().at("sequences")) {
    PathPlanner planner;
    std::size_t step_number = 0;
    for (const Json& step : sequence.at("steps")) {
      SCOPED_TRACE(sequence.at("name").get<std::string>() + ", step " + std::to_string(step_number++));
      const std::string call = step.at("call").get<std::string>();
      if (call == "build") {
        const MazeGrid maze = MazeGrid::from_json(mazes.at(step.at("maze").get<std::string>()));
        EXPECT_EQ(optional_json(planner.build(maze)), step.at("steps"));
        ++compared_builds;
      } else if (call == "route") {
        EXPECT_EQ(route_json(planner.route(ball_from(step.at("ball")))), step.at("route"));
        ++compared_routes;
      } else {
        ASSERT_EQ(call, "invalidate");
        planner.invalidate();
      }
      EXPECT_EQ(optional_json(planner.maze_id()), step.at("maze_id"));
    }
  }
  // The counts of golden/path_planner/README.md: a file cut short must not pass.
  EXPECT_EQ(compared_builds, 69);
  EXPECT_EQ(compared_routes, 632);
}

}  // namespace
}  // namespace ondos::vision
