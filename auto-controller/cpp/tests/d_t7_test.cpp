// Tests of D-T7 itself (run_test/d_t7.cpp): when it passes, when it fails and the inputs it refuses. They start from
// the params.json and the open room of the fixture.
#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <functional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "run_test/d_t7.h"
#include "run_test/train_env_inputs.h"
#include "run_test_fixture.h"

namespace ondos::auto_controller::test_runner {
namespace {

class SignsTest : public RunTestFixture {
 protected:
  void SetUp() override {
    RunTestFixture::SetUp();
    save_maze(room());
  }

  static Json params() { return fixture("D-T7"); }
  static Json room() { return json_from(fixture_dir("D-T7") / "maze.json"); }
  void save_maze(const Json& maze) const { std::ofstream(folder_ / "maze.json") << maze; }

  // The room with a wall on this side of the start cell; the neighbour has the same wall.
  static Json room_with_wall(int side, int neighbour_side, std::size_t row_step, std::size_t col_step) {
    Json maze = room();
    const auto row = maze.at("start_cell").at("row").get<std::size_t>();
    const auto col = maze.at("start_cell").at("col").get<std::size_t>();
    Json& walls = maze.at("walls");
    walls.at(row).at(col) = walls.at(row).at(col).get<int>() | side;
    Json& neighbour = walls.at(row + row_step).at(col + col_step);
    neighbour = neighbour.get<int>() | neighbour_side;
    return maze;
  }
};

TEST_F(SignsTest, PassesOnTheFixture) {
  const Outcome outcome = run(run_d_t7, params());
  EXPECT_TRUE(outcome.passed) << outcome.out;
  expect_line(outcome, "PASS  tilt_deg is positive and within max_tilt_deg  (3 deg, max_tilt_deg " +
                           number_text("%g", load_config().max_tilt_deg) +
                           "; maze d-t7-open-room, seed 7, randomize false)");
  expect_line(outcome, "PASS  +tilt_x moves the ball towards +x");
  expect_line(outcome, "PASS  +tilt_y moves the ball towards +y");
}

TEST_F(SignsTest, AWallInTheWayFailsOnlyItsOwnAxis) {
  Json changed = params();
  changed["min_move_mm"] = 20.0;  // well above the gap to the wall (4.5 mm), well below the free movement
  save_maze(room_with_wall(kWallEast, kWallWest, 0, 1));
  const Outcome east = run(run_d_t7, changed);
  EXPECT_EQ(east.failed_count, 1) << east.out;
  expect_line(east, "FAIL  +tilt_x moves the ball towards +x");

  save_maze(room_with_wall(kWallNorth, kWallSouth, 1, 0));
  const Outcome north = run(run_d_t7, changed);
  EXPECT_EQ(north.failed_count, 1) << north.out;
  expect_line(north, "FAIL  +tilt_y moves the ball towards +y");
}

TEST_F(SignsTest, FailsWhenTheBallMovesLessThanTheMinimum) {
  Json changed = params();
  changed["min_move_mm"] = 1000.0;
  const Outcome outcome = run(run_d_t7, changed);
  EXPECT_EQ(outcome.failed_count, 2) << outcome.out;
  expect_line(outcome, "at least 1000 mm needed");
}

TEST_F(SignsTest, FailsWhenTheBallMovesMoreSideways) {
  // With these seeds the random tilt offset of the plate is larger than the small tilt, so the ball rolls towards +x
  // but further to one side (+y with seed 16, -y with seed 23).
  Json changed = params();
  changed["tilt_deg"] = 0.3;
  changed["min_move_mm"] = 0.0;
  changed["randomize"] = true;
  for (const int seed : {16, 23}) {
    changed["seed"] = seed;
    const Outcome outcome = run(run_d_t7, changed);
    expect_line(outcome, "FAIL  +tilt_x moves the ball towards +x  (+");
  }
}

TEST_F(SignsTest, FailsWhenTheTiltIsHeldForNoTime) {
  for (const double duration_s : {0.0, -1e300}) {
    Json changed = params();
    changed["duration_s"] = duration_s;
    const Outcome outcome = run(run_d_t7, changed);
    EXPECT_EQ(outcome.failed_count, 2) << outcome.out;
    expect_line(outcome, "+0.0 mm towards +x, +0.0 mm sideways");
  }
}

TEST_F(SignsTest, ALongHoldStopsWithTheEpisode) {
  // The whole room is the exit, so the episode ends after exit_hold_frames (half a second).
  Json maze = room();
  maze["exit_radius_mm"] = 200.0;
  save_maze(maze);
  Json changed = params();
  changed["duration_s"] = 1e300;
  EXPECT_TRUE(run(run_d_t7, changed).passed);
  changed["min_move_mm"] = 30.0;  // more than in half a second, less than in the second of the fixture
  EXPECT_EQ(run(run_d_t7, changed).failed_count, 2);
}

TEST_F(SignsTest, RefusesATiltThatIsNotPositiveOrAboveTheLimit) {
  const double max_tilt_deg = load_config().max_tilt_deg;
  for (const double tilt_deg : {-3.0, 0.0, max_tilt_deg + 0.1}) {
    Json changed = params();
    changed["tilt_deg"] = tilt_deg;
    const Outcome outcome = run(run_d_t7, changed);
    EXPECT_EQ(outcome.failed_count, 1) << outcome.out;
    expect_line(outcome, "FAIL  tilt_deg is positive and within max_tilt_deg");
    EXPECT_EQ(outcome.out.find("moves the ball"), std::string::npos) << outcome.out;
  }
  Json limit = params();
  limit["tilt_deg"] = max_tilt_deg;
  EXPECT_TRUE(run(run_d_t7, limit).passed);
}

TEST_F(SignsTest, AnInputThatCannotBeUsedIsOneFailedCheck) {
  struct Case {
    std::function<void(Json&)> change;
    std::string line;
  };
  const std::vector<Case> cases = {
      {[](Json& p) { p.erase("tilt_deg"); }, "FAIL  params.json has the inputs of the test"},
      {[](Json& p) { p["duration_s"] = "1"; }, "FAIL  params.json has the inputs of the test"},
      {[](Json& p) { p["randomize"] = "yes"; }, "FAIL  params.json has the inputs of the test"},
      {[](Json& p) { p["seed"] = -1; }, "seed must be a whole number of at least 0, got -1"},
      {[](Json& p) { p["maze_file"] = "missing.json"; }, "FAIL  the maze file can be used"},
  };
  for (const Case& item : cases) {
    Json changed = params();
    item.change(changed);
    SCOPED_TRACE(changed.dump());
    const Outcome outcome = run(run_d_t7, changed);
    EXPECT_EQ(outcome.failed_count, 1) << outcome.out;
    expect_line(outcome, item.line);
  }
}

TEST_F(SignsTest, AMazeThatTrainEnvRefusesIsOneFailedCheck) {
  Json maze = room();
  maze["exit_cell"] = maze["start_cell"];
  save_maze(maze);
  const Outcome outcome = run(run_d_t7, params());
  EXPECT_EQ(outcome.failed_count, 1) << outcome.out;
  expect_line(outcome, "FAIL  TrainEnv accepts maze d-t7-open-room  (maze d-t7-open-room is not valid)");
}

}  // namespace
}  // namespace ondos::auto_controller::test_runner
