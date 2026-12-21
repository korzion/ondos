// Comparison test of the C-T6 simulation (#307, CONTRIBUTING, C++ port).
//
// _game_frames and write_synthetic_clip of vision/fixtures/C-T6/simulate_game.py ran on fixed inputs and their results
// were saved in golden/c_t6/ (see the README next to it). The C++ simulation gets the same inputs and must give the
// same game: the same ball at every frame, the same hits and, without noise, the same frames.
#include <gtest/gtest.h>

#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <string>
#include <vector>

#include "c_t6_simulation.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "plate_config.h"
#include "python_random.h"

namespace ondos::vision::tests {
namespace {

// The physics runs the same double operations in the same order on both sides; std::sin and Python's math.sin (the
// C library of each platform) may differ in the last bit, and the steps add up over a game.
constexpr double kPositionToleranceMm = 1e-6;
constexpr double kSpeedToleranceMmS = 1e-6;
constexpr int kMaxLevelDifference = 1;
constexpr double kMaxDifferentShare = 0.001;

std::string golden_path(const std::string& name) { return std::string(ONDOS_VISION_GOLDEN_DIR) + "/c_t6/" + name; }

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("python_c_t6_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

const MazeGrid& c_t6_maze() {
  static const MazeGrid maze = MazeGrid::load(ONDOS_C_T6_MAZE_FILE);
  return maze;
}

void expect_same_hits(const std::vector<GameHit>& actual, const Json& expected, const std::string& where) {
  ASSERT_EQ(actual.size(), expected.size()) << where;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    EXPECT_EQ(actual[i].t_s, expected[i].at("t_s").get<double>()) << where << ", hit " << i;
    EXPECT_EQ(actual[i].wall_side, expected[i].at("wall_side").get<std::string>()) << where << ", hit " << i;
  }
}

TEST(CT6SimulationComparison, SameGameAsPython) {
  for (const auto& expected : golden().at("games")) {
    const std::string where = "seed " + expected.at("seed").dump();
    PythonRandom random(expected.at("seed").get<std::uint32_t>());
    const std::vector<GameFrame> frames =
        game_frames(random, c_t6_maze(), expected.at("min_hit_speed_mm_s"), expected.at("duration_s"));
    ASSERT_EQ(static_cast<int>(frames.size()), expected.at("frame_count").get<int>()) << where;
    for (const auto& saved : expected.at("frames")) {
      const GameFrame& frame = frames.at(saved[0].get<std::size_t>());
      const std::string at = where + ", frame " + saved[0].dump();
      EXPECT_DOUBLE_EQ(frame.t_s, saved[1].get<double>()) << at;
      EXPECT_NEAR(frame.x_mm, saved[2].get<double>(), kPositionToleranceMm) << at;
      EXPECT_NEAR(frame.y_mm, saved[3].get<double>(), kPositionToleranceMm) << at;
      EXPECT_NEAR(frame.vx_mm_s, saved[4].get<double>(), kSpeedToleranceMmS) << at;
      EXPECT_NEAR(frame.vy_mm_s, saved[5].get<double>(), kSpeedToleranceMmS) << at;
    }
    std::vector<GameHit> hits;
    for (const GameFrame& frame : frames) {
      hits.insert(hits.end(), frame.hits.begin(), frame.hits.end());
    }
    expect_same_hits(hits, expected.at("hits"), where);
  }
}

TEST(CT6SimulationComparison, SameSyntheticClipAsPython) {
  for (const auto& expected : golden().at("clips")) {
    const std::string name = expected.at("name");
    int frame_index = 0;
    const SyntheticGame game = synthetic_game_clip(
        c_t6_maze(), expected.at("synthetic"), synthetic_plate_config(), [&](const cv::Mat& frame, double t_s) {
          EXPECT_DOUBLE_EQ(t_s, frame_index / expected.at("fps").get<double>()) << name;
          const std::string index = std::to_string(frame_index++);
          if (!expected.at("saved_frames").contains(index)) {
            return;
          }
          const std::string file = golden_path(expected.at("saved_frames").at(index).get<std::string>() + ".png");
          const cv::Mat saved = cv::imread(file, cv::IMREAD_UNCHANGED);
          ASSERT_EQ(frame.size(), saved.size()) << file;
          cv::Mat difference;
          cv::absdiff(frame, saved, difference);
          const cv::Mat values = difference.reshape(1);
          double largest = 0.0;
          cv::minMaxLoc(values, nullptr, &largest);
          EXPECT_LE(largest, kMaxLevelDifference) << file;
          EXPECT_LE(static_cast<double>(cv::countNonZero(values)) / static_cast<double>(values.total()),
                    kMaxDifferentShare)
              << file;
        });
    EXPECT_EQ(game.frame_count, expected.at("frame_count").get<int>()) << name;
    EXPECT_EQ(frame_index, game.frame_count) << name;
    EXPECT_EQ(c_t6_maze().maze_id(), expected.at("maze_id").get<std::string>()) << name;
    expect_same_hits(game.hits, expected.at("hits"), name);
  }
}

}  // namespace
}  // namespace ondos::vision::tests
