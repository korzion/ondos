// Comparison test of MazeView: the C++ class gets the messages of the real TypeScript class at the same ages and has to
// draw the same walls, path, exit, ball and text (CONTRIBUTING, "Comparison test"). The TypeScript output is in
// golden/maze_view.
#include "app/maze_view.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr double kTolerancePx = 1e-5;  // the golden numbers have 6 decimals
constexpr int kMazeAgeMs = 6000;       // older than every other message of a scenario

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/maze_view/ts_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

void expect_numbers(const std::vector<double>& actual, const Json& expected, const std::string& what) {
  ASSERT_EQ(actual.size(), expected.size()) << what;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    EXPECT_NEAR(actual[i], expected[i].get<double>(), kTolerancePx) << what << " " << i;
  }
}

class MazeViewComparisonTest : public CsAppTest {
 protected:
  // Publishes the messages at their ages, the oldest first, and draws the view at age 0.
  void play(MazeView& view, const Json& maze, const Json& scenario) {
    std::vector<Json> messages{Json::array({"vision/maze", kMazeAgeMs, maze})};
    messages.insert(messages.end(), scenario.at("messages").begin(), scenario.at("messages").end());
    std::stable_sort(messages.begin(), messages.end(),
                     [](const Json& a, const Json& b) { return a[1].get<int>() > b[1].get<int>(); });
    int age_ms = kMazeAgeMs;
    for (const Json& message : messages) {
      const int next_age_ms = message[1].get<int>();
      wait(age_ms - next_age_ms);
      age_ms = next_age_ms;
      vision_.publish(message[0].get<std::string>(), message[2]);
    }
    wait(age_ms);
    imgui_.draw_frame([&view] {
      ImGui::SetNextWindowSize({600.0F, 400.0F});
      ImGui::Begin("Maze");
      view.draw();
      ImGui::End();
    });
  }

  void wait(int duration_ms) {
    if (duration_ms > 0) {
      run_for(loop_, milliseconds(duration_ms));
    }
  }

  HeadlessImGui imgui_;
};

std::vector<std::vector<double>> lines_px(const MazeScene& scene, const MazeScale& scale, bool is_hit) {
  std::vector<std::vector<double>> lines;
  for (const WallLine& wall : scene.walls) {
    if (wall.is_hit == is_hit) {
      const MazeScale::Pixel start = scale.point_px(wall.start);
      const MazeScale::Pixel end = scale.point_px(wall.end);
      lines.push_back({start.x, start.y, end.x, end.y});
    }
  }
  return lines;
}

void expect_lines(const std::vector<std::vector<double>>& actual, const Json& expected, const std::string& what) {
  ASSERT_EQ(actual.size(), expected.size()) << what;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    expect_numbers(actual[i], expected[i], what + " " + std::to_string(i));
  }
}

void expect_circle(const MazeScale& scale, BoardPoint centre, double radius_mm, const Json& expected,
                   const std::string& what) {
  const MazeScale::Pixel pixel = scale.point_px(centre);
  expect_numbers({pixel.x, pixel.y, scale.length_px(radius_mm)}, expected, what);
}

void expect_ball(const MazeScene& scene, const MazeScale& scale, const Json& expected) {
  const bool has_live = !expected.at("ball").is_null();
  const bool has_lost = !expected.at("ball_lost").is_null();
  ASSERT_EQ(scene.ball.has_value(), has_live || has_lost);
  if (scene.ball) {
    EXPECT_EQ(scene.ball->is_live, has_live);
    expect_circle(scale, scene.ball->centre, scene.maze.ball_diameter_mm() / 2.0,
                  expected.at(has_live ? "ball" : "ball_lost"), "ball");
  }
}

TEST_F(MazeViewComparisonTest, DrawsWhatTheTypeScriptViewDrew) {
  const Json golden = load_golden();
  ASSERT_FALSE(golden.at("scenarios").empty());
  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    const std::string maze_name = scenario.at("maze");
    const Json& expected = scenario.at("expected");
    MazeView view(app_bus_, sender_, ui_log_);
    play(view, golden.at("mazes").at(maze_name), scenario);

    ASSERT_TRUE(view.scene());
    const MazeScene& scene = *view.scene();
    const MazeScale scale(scene.maze, golden.at("width_px"), golden.at("height_px"));
    expect_lines(lines_px(scene, scale, false), golden.at("walls").at(maze_name), "wall");
    expect_lines(lines_px(scene, scale, true), expected.at("wall_hit"), "hit wall");
    expect_circle(scale, scene.target, scene.maze.exit_radius_mm(), expected.at("exit"), "exit");
    std::vector<std::vector<double>> path;
    for (const BoardPoint& point : scene.path) {
      path.push_back({scale.point_px(point).x, scale.point_px(point).y});
    }
    expect_lines(path, expected.at("path"), "path point");
    expect_ball(scene, scale, expected);
    EXPECT_EQ(scene.has_no_path, expected.at("text") == "No path to the exit");
  }
}

}  // namespace
}  // namespace ondos::control_station
