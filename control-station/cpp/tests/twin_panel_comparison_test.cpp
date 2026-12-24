// Comparison test (CONTRIBUTING, C++ port): TwinPanel and its scene get the inputs the TypeScript TwinTab and
// ThreeTwinViewport got and must give the same outputs (tests/golden/twin_panel/README.md).
#include <gtest/gtest.h>

#include <cmath>
#include <cstddef>
#include <fstream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "app/maze_scene.h"
#include "app/test_log.h"
#include "app/twin_panel.h"
#include "app/twin_scene.h"
#include "cs_app_test_support.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::control_station {
namespace {

// Counts given in tests/golden/twin_panel/README.md: a golden file with fewer cases must not pass.
constexpr std::size_t kGoldenMazeCount = 8;
constexpr std::size_t kGoldenTiltCount = 6;
constexpr std::size_t kGoldenFrameCount = 200;
// Math.sin, Math.cos and three.js's vector arithmetic against std::sin, std::cos and ours: the last bits may differ.
constexpr double kTolerance = 1e-9;
constexpr double kMsPerS = 1000.0;

Json load_golden() {
  std::ifstream file(std::string(ONDOS_GOLDEN_DIR) + "/twin_panel/ts_golden.json");
  return Json::parse(file);
}

const Json& golden() {
  static const Json kGolden = load_golden();
  return kGolden;
}

msg::VisionMaze parse_maze(const Json& message) {
  CheckLog log;
  const std::optional<msg::VisionMaze> maze = parse_message<msg::VisionMaze>(message, log);
  if (!maze) {
    throw std::runtime_error("golden maze is not a vision/maze message: " + message.dump());
  }
  return *maze;
}

void expect_near(double actual, const Json& expected, const std::string& where) {
  EXPECT_NEAR(actual, expected.get<double>(), kTolerance) << where;
}

TEST(TwinSceneComparison, SameMazePartsAndFirstViewAsTheTypeScriptViewport) {
  const Json& cases = golden().at("mazes");
  ASSERT_EQ(cases.size(), kGoldenMazeCount);
  for (const Json& item : cases) {
    const msg::VisionMaze message = parse_maze(item.at("maze"));
    const std::string where = message.maze_id;
    const std::optional<MazeGrid> maze = read_maze(message);
    ASSERT_TRUE(maze.has_value()) << where;
    const TwinMazeParts parts = twin_maze_parts(*maze, message.target_cell);

    const Json& walls = item.at("walls");
    ASSERT_EQ(parts.walls.size(), walls.size()) << where;
    for (std::size_t i = 0; i < walls.size(); ++i) {
      const TwinBox& wall = parts.walls[i];
      for (std::size_t axis = 0; axis < 3; ++axis) {
        expect_near(wall.centre_mm[axis], walls[i].at(axis), where + " wall " + std::to_string(i));
        expect_near(wall.size_mm[axis], walls[i].at(3 + axis), where + " wall " + std::to_string(i));
      }
      EXPECT_EQ(wall.is_outer, walls[i].at(6).get<bool>()) << where << " wall " << i;
    }
    const Json& plate = item.at("plate");
    for (std::size_t axis = 0; axis < 3; ++axis) {
      expect_near(parts.plate.centre_mm[axis], plate.at(axis), where + " plate");
      expect_near(parts.plate.size_mm[axis], plate.at(3 + axis), where + " plate");
    }
    expect_near(parts.target_mm.x_mm, item.at("target").at(0), where + " target");
    expect_near(parts.target_mm.y_mm, item.at("target").at(1), where + " target");
    expect_near(parts.target_radius_mm, item.at("target").at(2), where + " target");
    expect_near(parts.ball_radius_mm, item.at("ball_radius_mm"), where);
    expect_near(parts.view_size_mm, item.at("view_size_mm"), where);
    expect_near(parts.maze_centre_mm.x_mm, item.at("view_centre_mm").at(0), where);
    expect_near(parts.maze_centre_mm.y_mm, item.at("view_centre_mm").at(1), where);
    expect_near(0.0, item.at("view_centre_mm").at(2), where);
    expect_near(parts.view_turn_rad, item.at("view_turn_rad"), where);
    for (std::size_t i = 0; i < parts.side_label_mm.size(); ++i) {
      expect_near(parts.side_label_mm[i].x_mm, item.at("side_labels_mm").at(i).at(0), where + " label");
      expect_near(parts.side_label_mm[i].y_mm, item.at("side_labels_mm").at(i).at(1), where + " label");
    }

    const TwinCamera camera = default_camera(parts.maze_centre_mm, parts.view_size_mm, parts.view_turn_rad);
    const Vec3 position_mm = camera.position_mm();
    for (std::size_t axis = 0; axis < 3; ++axis) {
      expect_near(position_mm[axis], item.at("camera_mm").at(axis), where + " camera");
    }
    expect_near(camera.min_distance_mm, item.at("camera_limits_mm").at(0), where + " camera");
    expect_near(camera.max_distance_mm, item.at("camera_limits_mm").at(1), where + " camera");
  }
}

TEST(TwinSceneComparison, SameTiltAsTheTypeScriptViewport) {
  const Json& cases = golden().at("tilts");
  ASSERT_EQ(cases.size(), kGoldenTiltCount);
  for (const Json& item : cases) {
    const double tilt_x_deg = item.at("tilt_x_deg").get<double>();
    const double tilt_y_deg = item.at("tilt_y_deg").get<double>();
    for (const Json& pair : item.at("points")) {
      const Vec3 plate_point{pair.at(0).at(0).get<double>(), pair.at(0).at(1).get<double>(),
                             pair.at(0).at(2).get<double>()};
      const Vec3 board_point = tilted_point(plate_point, tilt_x_deg, tilt_y_deg);
      for (std::size_t axis = 0; axis < 3; ++axis) {
        expect_near(board_point[axis], pair.at(1).at(axis), "tilt " + item.dump());
      }
    }
  }
}

std::string look_name(BallLook look) {
  switch (look) {
    case BallLook::kNormal:
      return "normal";
    case BallLook::kPredicted:
      return "predicted";
    case BallLook::kLost:
      return "lost";
    case BallLook::kStale:
      break;
  }
  return "stale";
}

class TwinPanelComparison : public CsAppTest {
 protected:
  TemporaryFile log_file_{"twin_log.jsonl"};
  double clock_s_ = golden().at("start_time_s").get<double>();
};

TEST_F(TwinPanelComparison, SameFramesStatusStatsAndLogAsTheTypeScriptTab) {
  TwinPanel panel(app_bus_, TestLog(log_file_.path()), TwinClocks{[this] { return clock_s_; }, [] { return 0.0; }});
  panel.on_open();
  const double start_s = clock_s_;
  const Json& frames = golden().at("run").at("frames");
  ASSERT_EQ(frames.size(), kGoldenFrameCount);
  std::size_t frame_index = 0;
  for (const Json& step : golden().at("run").at("steps")) {
    clock_s_ = start_s + step.at(0).get<double>() / kMsPerS;
    const std::string kind = step.at(1).get<std::string>();
    if (kind == "click_stats") {
      panel.toggle_stats();
      continue;
    }
    if (kind != "frame") {
      ReceivedMessage received;
      received.topic = kind;
      received.message = step.at(2);
      received.t_recv_s = clock_s_;
      panel.on_message(received);
      continue;
    }
    panel.run_frame();
    ASSERT_LT(frame_index, frames.size());
    const Json& expected = frames[frame_index];
    const std::string where = "frame at " + std::to_string(expected.at("t_ms").get<int>()) + " ms";
    EXPECT_EQ(panel.scene().is_stale(), expected.at("stale").get<bool>()) << where;
    EXPECT_EQ(panel.status_text(), expected.at("status").get<std::string>()) << where;
    EXPECT_EQ(panel.stats_text(), expected.at("stats").get<std::string>()) << where;
    const TwinFrame& frame = panel.built_frame();
    const Json& expected_frame = expected.at("frame");
    EXPECT_EQ(look_name(frame.ball_look), expected_frame.at("ball_look").get<std::string>()) << where;
    ASSERT_EQ(frame.ball_mm.has_value(), !expected_frame.at("ball").is_null()) << where;
    if (frame.ball_mm) {
      expect_near(frame.ball_mm->x_mm, expected_frame.at("ball").at("x_mm"), where);
      expect_near(frame.ball_mm->y_mm, expected_frame.at("ball").at("y_mm"), where);
    }
    expect_near(frame.tilt_x_deg, expected_frame.at("tilt_x_deg"), where);
    expect_near(frame.tilt_y_deg, expected_frame.at("tilt_y_deg"), where);
    const Json& points = expected_frame.at("target_points_mm");
    ASSERT_EQ(frame.target_points_mm.size(), points.size()) << where;
    for (std::size_t i = 0; i < points.size(); ++i) {
      expect_near(frame.target_points_mm[i].x_mm, points[i].at(0), where);
      expect_near(frame.target_points_mm[i].y_mm, points[i].at(1), where);
    }
    ++frame_index;
  }
  EXPECT_EQ(frame_index, frames.size());

  // One log line per frame with the same drawn_s and the same send times.
  const std::vector<Json> lines = log_file_.json_lines();
  ASSERT_EQ(lines.size(), frames.size());
  for (std::size_t i = 0; i < lines.size(); ++i) {
    const Json& expected = frames[i].at("log");
    expect_near(lines[i].at("drawn_s").get<double>(), expected.at("drawn_s"), "log line " + std::to_string(i));
    ASSERT_EQ(lines[i].at("sent_s").size(), expected.at("sent_s").size()) << "log line " << i;
    for (std::size_t k = 0; k < expected.at("sent_s").size(); ++k) {
      expect_near(lines[i].at("sent_s").at(k).get<double>(), expected.at("sent_s").at(k), "log line " + std::to_string(i));
    }
    EXPECT_TRUE(lines[i].contains("t_s"));
  }
}

}  // namespace
}  // namespace ondos::control_station
