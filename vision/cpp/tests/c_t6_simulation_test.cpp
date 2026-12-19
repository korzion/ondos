// Unit tests of the C-T6 simulation (#307). Python has no unit tests for simulate_game.py (run_test.py uses it); these
// check the game against its rules.
#include <gtest/gtest.h>

#include <cmath>
#include <opencv2/core.hpp>
#include <set>
#include <string>
#include <vector>

#include "c_t6_simulation.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "plate_config.h"
#include "python_random.h"

namespace ondos::vision::tests {
namespace {

const MazeGrid& c_t6_maze() {
  static const MazeGrid maze = MazeGrid::load(ONDOS_C_T6_MAZE_FILE);
  return maze;
}

std::vector<GameFrame> one_game(std::uint32_t seed, double duration_s, double min_hit_speed_mm_s = 30.0) {
  PythonRandom random(seed);
  return game_frames(random, c_t6_maze(), min_hit_speed_mm_s, duration_s);
}

TEST(CT6Simulation, TheGameHasOneFramePerCameraPeriodAndStartsInTheStartCell) {
  const std::vector<GameFrame> frames = one_game(243, 2.0);
  ASSERT_EQ(frames.size(), 60U);
  EXPECT_DOUBLE_EQ(frames.front().t_s, 1.0 / kCameraFpsHz);
  EXPECT_DOUBLE_EQ(frames.back().t_s, 2.0);
  const BoardPoint start = c_t6_maze().cell_centre_mm(c_t6_maze().start_cell().value());
  EXPECT_NEAR(frames.front().x_mm, start.x_mm, 1.0);  // it has only just started to roll
  EXPECT_NEAR(frames.front().y_mm, start.y_mm, 1.0);
}

TEST(CT6Simulation, TheSameSeedGivesTheSameGameAndAnotherSeedAnotherOne) {
  const auto first = one_game(5, 10.0);
  const auto again = one_game(5, 10.0);
  const auto other = one_game(6, 10.0);
  ASSERT_EQ(first.size(), again.size());
  for (std::size_t i = 0; i < first.size(); ++i) {
    EXPECT_EQ(first[i].x_mm, again[i].x_mm);
    EXPECT_EQ(first[i].y_mm, again[i].y_mm);
  }
  EXPECT_NE(first.back().x_mm, other.back().x_mm);
}

TEST(CT6Simulation, TheBallStaysInsideTheOuterWalls) {
  const MazeGrid& maze = c_t6_maze();
  const double inset_mm = maze.wall_thickness_mm() / 2 + maze.ball_diameter_mm() / 2;
  const double low_x = maze.origin_mm().x_mm + inset_mm;
  const double high_x = maze.origin_mm().x_mm + maze.cols() * maze.cell_size_mm() - inset_mm;
  const double low_y = maze.origin_mm().y_mm + inset_mm;
  const double high_y = maze.origin_mm().y_mm + maze.rows() * maze.cell_size_mm() - inset_mm;
  for (const GameFrame& frame : one_game(58, 60.0)) {
    ASSERT_GE(frame.x_mm, low_x - 1e-9);
    ASSERT_LE(frame.x_mm, high_x + 1e-9);
    ASSERT_GE(frame.y_mm, low_y - 1e-9);
    ASSERT_LE(frame.y_mm, high_y + 1e-9);
  }
}

TEST(CT6Simulation, HitsAreOnTheOuterWallsInOrderAndOnTheMillisecond) {
  const std::set<std::string> sides{"n", "e", "s", "w"};
  double last_s = 0.0;
  int hits = 0;
  for (const GameFrame& frame : one_game(58, 60.0)) {
    for (const GameHit& hit : frame.hits) {
      ++hits;
      EXPECT_EQ(sides.count(hit.wall_side), 1U) << hit.wall_side;
      EXPECT_GE(hit.t_s, last_s);
      EXPECT_LE(hit.t_s, frame.t_s + 0.0005);  // rounded to the millisecond
      EXPECT_NEAR(hit.t_s * 1000.0, std::round(hit.t_s * 1000.0), 1e-6);
      last_s = hit.t_s;
    }
  }
  EXPECT_GT(hits, 10);
}

TEST(CT6Simulation, AHigherHitSpeedLeavesOutTheGentlerHits) {
  int gentle = 0;
  int hard = 0;
  for (const GameFrame& frame : one_game(58, 60.0, 30.0)) {
    gentle += static_cast<int>(frame.hits.size());
  }
  for (const GameFrame& frame : one_game(58, 60.0, 100.0)) {
    hard += static_cast<int>(frame.hits.size());
  }
  EXPECT_LT(hard, gentle);
}

TEST(CT6Simulation, TheSyntheticClipIsStillAtTheStartAndShowsTheBall) {
  const Json synthetic{{"game_s", 1.0}, {"still_s", 0.2}, {"seed", 4}, {"noise_sigma", 0.0}};
  std::vector<cv::Mat> frames;
  const SyntheticGame game = synthetic_game_clip(c_t6_maze(), synthetic, synthetic_plate_config(),
                                                 [&frames](const cv::Mat& frame, double) { frames.push_back(frame); });
  ASSERT_EQ(game.frame_count, 6 + 30);  // still_s 0.2 at 30 fps, then 1 s of game
  ASSERT_EQ(frames.size(), static_cast<std::size_t>(game.frame_count));
  for (int i = 1; i < 6; ++i) {
    EXPECT_EQ(cv::norm(frames[0], frames[i], cv::NORM_INF), 0.0) << i;  // still: the ball rests at the start
  }
  const cv::Mat plate = camera_frame(c_t6_maze(), synthetic_plate_config());
  EXPECT_GT(cv::norm(frames[0], plate, cv::NORM_INF), 0.0);  // the ball is drawn
}

}  // namespace
}  // namespace ondos::vision::tests
