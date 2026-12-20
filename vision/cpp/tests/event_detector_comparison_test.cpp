// Comparison test of the EventDetector port (CONTRIBUTING, C++ port).
//
// The Python EventDetector (vision/event_detector.py) was given the ball samples of
// golden/event_detector/python_event_detector_golden.json: the samples of its unit tests, the exit marker from every
// side, live changes of the variables, and balls rolling and bouncing in eight mazes through the BallFilter, with
// missed detections and a maze that changes in the middle. Its answers are saved there (see
// golden/event_detector/README.md). The C++ detector gets the same samples and must give the same is_on_exit and the
// same wall hits.
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <map>
#include <optional>
#include <string>

#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/event_detector.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {
namespace {

const Json& python_golden() {
  static const Json golden = [] {
    std::ifstream input(std::filesystem::path(ONDOS_VISION_GOLDEN_DIR) / "event_detector" /
                            "python_event_detector_golden.json",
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

TEST(EventDetectorComparison, TheBallFieldsAreThoseOfBallState) {
  EXPECT_EQ(python_golden().at("ball_fields"),
            Json::parse(R"(["x_mm", "y_mm", "vx_mm_s", "vy_mm_s", "is_visible", "is_predicted", "meas_x_mm",
                            "meas_y_mm"])"));
}

TEST(EventDetectorComparison, SameAnswersAsThePythonDetector) {
  std::map<std::string, MazeGrid> mazes;
  for (const auto& [name, fields] : python_golden().at("mazes").items()) {
    mazes.emplace(name, MazeGrid::from_json(fields));
  }
  std::size_t samples = 0;
  std::size_t hits = 0;
  std::size_t on_exit = 0;
  for (const Json& sequence : python_golden().at("sequences")) {
    const std::string name = sequence.at("name").get<std::string>();
    VisionVariables variables;
    ASSERT_FALSE(variables.apply(sequence.at("variables")).is_rejected()) << name;
    EventDetector detector(variables);
    std::size_t step_number = 0;
    for (const Json& step : sequence.at("steps")) {
      const std::string where = name + ", step " + std::to_string(step_number++);
      if (step.contains("variables")) {
        ASSERT_FALSE(variables.apply(step.at("variables")).is_rejected()) << where;
        continue;
      }
      const EventDetection detection =
          detector.update(ball_from(step.at("ball")), mazes.at(step.at("maze").get<std::string>()));
      EXPECT_EQ(detection.is_on_exit, step.at("is_on_exit").get<bool>()) << where;
      Json wall_hits = Json::array();
      for (const msg::VisionEvent& hit : detection.wall_hits) {
        wall_hits.push_back(message_fields(hit));
      }
      EXPECT_EQ(wall_hits, step.at("wall_hits")) << where;
      ++samples;
      hits += detection.wall_hits.size();
      on_exit += detection.is_on_exit ? 1U : 0U;
    }
  }
  // the golden data covers what it says in its README
  EXPECT_EQ(samples, 4167U);
  EXPECT_EQ(hits, 254U);
  EXPECT_EQ(on_exit, 192U);
}

}  // namespace
}  // namespace ondos::vision
