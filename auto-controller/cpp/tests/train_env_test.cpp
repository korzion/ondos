// Unit tests of the TrainEnv family (IF-08), ported from auto-controller/ai/tests/test_train_env.py; the C++-only
// parts (config loader, TrainRandom, maze folder) have their own tests here.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <limits>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "ondos/auto_controller/episode_params.h"
#include "ondos/auto_controller/plate_world.h"
#include "ondos/auto_controller/simulated_vision.h"
#include "ondos/auto_controller/train_env.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/auto_controller/wall_segment.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {
namespace {

constexpr double kCellSizeMm = 25.0;
constexpr double kExitRadiusMm = 8.0;
constexpr double kBallDiameterMm = 14.0;
constexpr int kStepsToRoll = 30;  // one second at the slowest camera rate; enough to roll at least one cell
constexpr double kAlwaysPerS = 1e6;  // an occlusion rate that starts an occlusion in every frame near a wall
constexpr double kLongerThanLostTimeoutMs = 300.0;  // occlusion length above the default lost_timeout_ms (200 ms)
constexpr int kRandomSteps = 300;  // ten seconds of random actions at the slowest camera rate
constexpr double kDefaultRestitutionSpeedMmS = 200.0;  // Bullet bounces only faster hits by default
constexpr double kWallFaceGapMm = 20.0;  // the ball starts this far from the east wall face of the start cell
constexpr double kBounceSpeedMmS = 20.0;  // a speed back from the wall that is clearly a bounce
constexpr int kTwoSecondsOfPhysics = 2 * kPhysicsHz;
constexpr double kTooLargeCellMm = 150.0;  // 3 x 150 mm does not fit on the 208 mm plate
constexpr std::size_t kSeedsToDraw = 20;
constexpr double kFramePeriodS = 0.005;  // short frames, so an occlusion's length is measured to 5 ms
constexpr double kNoiseStdMm = 2.0;
constexpr int kNoiseFrames = 5000;  // 10000 noise values: the spread is known to about 1 %
constexpr double kSpreadTolerance = 0.05;
constexpr double kShortestOcclusionMs = 100.0;
constexpr double kLongestOcclusionMs = 200.0;
constexpr int kOcclusions = 20;

std::filesystem::path repo_dir() { return std::filesystem::path(ONDOS_REPO_DIR); }
std::filesystem::path mazes_dir() { return repo_dir() / "shared" / "mazes"; }
std::filesystem::path config_path() { return repo_dir() / "auto-controller" / "ai" / "config" / "train_env.json"; }
TrainEnvConfig default_config() { return load_train_env_config(config_path()); }

Json cell_json(std::optional<Cell> cell) {
  return cell ? Json{{"row", cell->row}, {"col", cell->col}} : Json(nullptr);
}

// A maze with only its outer walls, centred on the board origin (D4), with cells of cell_size_mm.
MazeGrid open_maze(int rows, int cols, std::optional<Cell> start_cell, Cell exit_cell,
                   double cell_size_mm = kCellSizeMm) {
  Json walls = Json::array();
  for (int row = 0; row < rows; ++row) {
    Json line = Json::array();
    for (int col = 0; col < cols; ++col) {
      line.push_back((row == 0 ? kWallSouth : 0) | (row == rows - 1 ? kWallNorth : 0) | (col == 0 ? kWallWest : 0) |
                     (col == cols - 1 ? kWallEast : 0));
    }
    walls.push_back(line);
  }
  const double origin_x_mm = -cols * cell_size_mm / 2.0;
  const double origin_y_mm = -rows * cell_size_mm / 2.0;
  return MazeGrid::from_json(Json{
      {"maze_id", "test-open"},
      {"cell_size_mm", cell_size_mm},
      {"rows", rows},
      {"cols", cols},
      {"origin_x_mm", origin_x_mm},
      {"origin_y_mm", origin_y_mm},
      {"walls", walls},
      {"wall_thickness_mm", 2.0},
      {"wall_height_mm", 10.0},
      {"start_cell", cell_json(start_cell)},
      {"exit_cell", cell_json(exit_cell)},
      {"exit_x_mm", origin_x_mm + (exit_cell.col + 0.5) * cell_size_mm},
      {"exit_y_mm", origin_y_mm + (exit_cell.row + 0.5) * cell_size_mm},
      {"exit_radius_mm", kExitRadiusMm},
      {"ball_diameter_mm", kBallDiameterMm},
  });
}

// A 3 x 3 room: start in the middle, exit in a corner.
MazeGrid room() { return open_maze(3, 3, Cell{1, 1}, Cell{2, 2}); }
// A corridor along +x: start at the west end, exit at the east end.
MazeGrid corridor() { return open_maze(1, 4, Cell{0, 0}, Cell{0, 3}); }

TrainResetOptions options_for(const MazeGrid& maze, bool randomize) {
  TrainResetOptions options;
  options.maze = maze;
  options.randomize = randomize;
  return options;
}

// Apply the same target tilt for some steps; returns the last step's outputs.
TrainStepResult roll(TrainEnv& env, std::array<double, 2> action_deg, int steps = kStepsToRoll) {
  TrainStepResult result;
  for (int i = 0; i < steps; ++i) {
    result = env.step(action_deg);
    if (result.terminated || result.truncated) {
      break;
    }
  }
  return result;
}

// ------------------------------------------------------------------ TrainEnv (test_train_env.py)

TEST(TrainEnv, ResetGivesTheIf08RawState) {
  TrainEnv env(default_config(), mazes_dir());
  const TrainResetResult reset = env.reset(1, options_for(room(), true));
  EXPECT_EQ(reset.info.maze.maze_id(), "test-open");
  EXPECT_DOUBLE_EQ(reset.info.env_params.at("max_tilt_deg").get<double>(), env.config().max_tilt_deg);
  EXPECT_TRUE(reset.info.env_params.contains("start_offset_mm"));
  // The ball is seen at the start, and Vision's filter starts a new track at rest (shared BallFilter).
  EXPECT_TRUE(reset.observation.is_visible);
  EXPECT_FALSE(reset.observation.is_predicted);
  EXPECT_EQ(reset.observation.vx_mm_s, 0.0);
  EXPECT_EQ(reset.observation.vy_mm_s, 0.0);
}

TEST(TrainEnv, RouteTargetsComeFromTheSharedRouteFunction) {
  TrainEnv env(default_config(), mazes_dir());
  const TrainResetResult reset = env.reset(1, options_for(corridor(), false));
  // From the west end the next three cell centres along the corridor (C.5, plan/route).
  ASSERT_EQ(reset.info.target_points_mm.size(), 3U);
  const std::array<double, 3> expected_x_mm = {-12.5, 12.5, 37.5};
  for (std::size_t i = 0; i < expected_x_mm.size(); ++i) {
    EXPECT_EQ(reset.info.target_points_mm[i].x_mm, expected_x_mm[i]);
    EXPECT_EQ(reset.info.target_points_mm[i].y_mm, 0.0);
  }
}

TEST(TrainEnv, PositiveTiltXRollsTheBallToPlusX) {
  TrainEnv env(default_config(), mazes_dir());
  const TrainObservation start = env.reset(1, options_for(room(), false)).observation;
  const TrainObservation end = roll(env, {env.config().max_tilt_deg, 0.0}).observation;
  EXPECT_GT(end.x_mm, start.x_mm + kCellSizeMm / 2.0);
  EXPECT_LT(std::abs(end.y_mm - start.y_mm), kCellSizeMm / 2.0);
}

TEST(TrainEnv, PositiveTiltYRollsTheBallToPlusY) {
  TrainEnv env(default_config(), mazes_dir());
  const TrainObservation start = env.reset(1, options_for(room(), false)).observation;
  const TrainObservation end = roll(env, {0.0, env.config().max_tilt_deg}).observation;
  EXPECT_GT(end.y_mm, start.y_mm + kCellSizeMm / 2.0);
  EXPECT_LT(std::abs(end.x_mm - start.x_mm), kCellSizeMm / 2.0);
}

TEST(TrainEnv, BallRollingIntoAWallIsAWallHit) {
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(room(), false));
  std::set<msg::WallSide> sides;
  for (int i = 0; i < kStepsToRoll; ++i) {
    for (const TrainWallHit& hit : env.step({env.config().max_tilt_deg, 0.0}).info.wall_hits) {
      sides.insert(hit.wall_side);
      EXPECT_GE(hit.impact_speed_mm_s, env.config().wall_hit_min_speed_mm_s);
    }
  }
  EXPECT_EQ(sides.count(msg::WallSide::kE), 1U);
}

TEST(TrainEnv, BallHeldOnTheExitEndsTheEpisode) {
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(corridor(), false));
  const TrainStepResult result = roll(env, {env.config().max_tilt_deg, 0.0}, 10 * kStepsToRoll);
  EXPECT_TRUE(result.terminated);
  EXPECT_FALSE(result.truncated);
  EXPECT_TRUE(result.info.is_on_exit);
  EXPECT_EQ(result.info.cell, (Cell{0, 3}));
  EXPECT_EQ(result.info.distance_to_exit_cells, 0);
}

TEST(TrainEnv, TimeLimitTruncatesTheEpisode) {
  TrainEnvConfig config = default_config();
  config.time_limit_s = 1.0;
  TrainEnv env(config, mazes_dir());
  env.reset(1, options_for(room(), false));
  const TrainStepResult result = roll(env, {0.0, 0.0}, 10 * kStepsToRoll);
  EXPECT_TRUE(result.truncated);
  EXPECT_FALSE(result.terminated);
}

TEST(TrainEnv, SameSeedRepeatsTheEpisode) {
  std::vector<TrainObservation> observations;
  for (int run = 0; run < 2; ++run) {
    TrainEnv env(default_config(), mazes_dir());
    env.reset(7, options_for(room(), true));
    observations.push_back(roll(env, {1.0, -2.0}, 10).observation);
  }
  EXPECT_EQ(observations[0].x_mm, observations[1].x_mm);
  EXPECT_EQ(observations[0].y_mm, observations[1].y_mm);
  EXPECT_EQ(observations[0].vx_mm_s, observations[1].vx_mm_s);
  EXPECT_EQ(observations[0].vy_mm_s, observations[1].vy_mm_s);
  EXPECT_EQ(observations[0].tilt_x_deg, observations[1].tilt_x_deg);
  EXPECT_EQ(observations[0].tilt_y_deg, observations[1].tilt_y_deg);
  EXPECT_EQ(observations[0].is_visible, observations[1].is_visible);
  EXPECT_EQ(observations[0].is_predicted, observations[1].is_predicted);
}

TEST(TrainEnv, ResetWithTheSameSeedOnOneEnvRepeatsTheEpisode) {
  // The Evaluator (#320) reuses one env with fixed seeds, so a seed must restart the random numbers.
  TrainEnv env(default_config(), mazes_dir());
  std::vector<Json> params;
  std::vector<TrainObservation> observations;
  for (int run = 0; run < 2; ++run) {
    params.push_back(env.reset(7, options_for(room(), true)).info.env_params);
    observations.push_back(roll(env, {1.0, -2.0}, 10).observation);
    env.reset(std::nullopt, options_for(room(), true));  // draws more numbers between the two runs
    roll(env, {-1.0, 2.0}, 10);
  }
  EXPECT_EQ(params[0], params[1]);
  EXPECT_EQ(observations[0].x_mm, observations[1].x_mm);
  EXPECT_EQ(observations[0].y_mm, observations[1].y_mm);
  EXPECT_EQ(observations[0].vx_mm_s, observations[1].vx_mm_s);
  EXPECT_EQ(observations[0].vy_mm_s, observations[1].vy_mm_s);
  EXPECT_EQ(observations[0].is_visible, observations[1].is_visible);
}

TEST(TrainEnv, ResetWithoutSeedGoesOnWithTheRandomNumbers) {
  TrainEnv env(default_config(), mazes_dir());
  const Json first = env.reset(7, options_for(room(), true)).info.env_params;
  const Json second = env.reset(std::nullopt, options_for(room(), true)).info.env_params;
  EXPECT_NE(first.at("friction_coeff"), second.at("friction_coeff"));
}

TEST(TrainEnv, RandomizedParametersStayInTheirRanges) {
  const TrainEnvConfig config = default_config();
  TrainEnv env(config, mazes_dir());
  for (std::uint64_t seed = 0; seed < 20; ++seed) {
    const Json params = env.reset(seed, options_for(room(), true)).info.env_params;
    const double friction = params.at("friction_coeff").get<double>();
    EXPECT_GE(friction, config.friction_coeff.random_min);
    EXPECT_LE(friction, config.friction_coeff.random_max);
    const double offset_mm = params.at("start_offset_mm").at(0).get<double>();
    EXPECT_LE(std::abs(offset_mm), config.start_offset_cells.random_max * kCellSizeMm);
    // A frame period lasts a whole number of physics steps.
    const double physics_steps = params.at("step_dt_s").get<double>() * kPhysicsHz;
    EXPECT_NEAR(physics_steps, std::round(physics_steps), 1e-9);
  }
}

TEST(TrainEnv, RandomizeDrawsLatencyAndNoiseAndWithoutItTheNominalValuesAreUsed) {
  const TrainEnvConfig config = default_config();
  TrainEnv env(config, mazes_dir());
  std::set<double> latencies_ms;
  std::set<double> noises_mm;
  for (std::uint64_t seed = 0; seed < kSeedsToDraw; ++seed) {
    const Json params = env.reset(seed, options_for(room(), true)).info.env_params;
    const double latency_ms = params.at("latency_ms").get<double>();
    const double noise_mm = params.at("noise_std_mm").get<double>();
    EXPECT_GE(latency_ms, config.latency_ms.random_min);
    EXPECT_LE(latency_ms, config.latency_ms.random_max);
    EXPECT_GE(noise_mm, config.noise_std_mm.random_min);
    EXPECT_LE(noise_mm, config.noise_std_mm.random_max);
    latencies_ms.insert(latency_ms);
    noises_mm.insert(noise_mm);
  }
  EXPECT_EQ(latencies_ms.size(), kSeedsToDraw);
  EXPECT_EQ(noises_mm.size(), kSeedsToDraw);
  const Json nominal = env.reset(0, options_for(room(), false)).info.env_params;
  EXPECT_EQ(nominal.at("latency_ms").get<double>(), config.latency_ms.nominal);
  EXPECT_EQ(nominal.at("noise_std_mm").get<double>(), config.noise_std_mm.nominal);
}

TEST(TrainEnv, MazeWithoutStartCellStartsSomewhereElseThanTheExit) {
  const MazeGrid maze = open_maze(2, 2, std::nullopt, Cell{1, 1});
  TrainEnv env(default_config(), mazes_dir());
  std::set<std::pair<int, int>> start_cells;
  for (std::uint64_t seed = 0; seed < 10; ++seed) {
    const TrainObservation observation = env.reset(seed, options_for(maze, false)).observation;
    const std::optional<Cell> cell = maze.cell_of(BoardPoint{observation.x_mm, observation.y_mm});
    ASSERT_TRUE(cell.has_value());
    EXPECT_NE(*cell, maze.exit_cell());
    start_cells.insert({cell->row, cell->col});
  }
  EXPECT_GT(start_cells.size(), 1U);  // the start cell is drawn, not fixed
}

TEST(TrainEnv, WithoutAMazeAFileFromTheMazesFolderIsUsed) {
  TrainEnv env(default_config(), mazes_dir());
  std::set<std::string> maze_ids;
  for (std::uint64_t seed = 0; seed < 20; ++seed) {
    maze_ids.insert(env.reset(seed).info.maze.maze_id());
  }
  EXPECT_GT(maze_ids.size(), 1U);
  for (const std::string& id : maze_ids) {
    EXPECT_TRUE(std::filesystem::exists(mazes_dir() / (id + ".json"))) << id;
  }
}

TEST(TrainEnv, FolderWithoutMazeFilesIsRefused) {
  const std::filesystem::path empty = std::filesystem::temp_directory_path() /
                                      ("ondos_train_env_" + std::to_string(std::random_device{}()));
  std::filesystem::create_directories(empty);
  TrainEnv env(default_config(), empty);
  EXPECT_THROW(env.reset(1), std::runtime_error);
  std::filesystem::remove_all(empty);
}

TEST(TrainEnv, ActionMustBeFinite) {
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(room(), true));
  EXPECT_THROW(env.step({1.0, std::numeric_limits<double>::quiet_NaN()}), std::invalid_argument);
  EXPECT_THROW(env.step({std::numeric_limits<double>::infinity(), 0.0}), std::invalid_argument);
}

TEST(TrainEnv, ActionAboveTheLimitIsLimited) {
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(room(), false));
  TrainObservation observation;
  for (int i = 0; i < kStepsToRoll; ++i) {
    observation = env.step({100.0, -100.0}).observation;
  }
  EXPECT_DOUBLE_EQ(observation.tilt_x_deg, env.config().max_tilt_deg);
  EXPECT_DOUBLE_EQ(observation.tilt_y_deg, -env.config().max_tilt_deg);
}

TEST(TrainEnv, VelocityComesFromTheFilterAndFollowsTheBall) {
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(room(), false));
  const TrainObservation observation = roll(env, {env.config().max_tilt_deg, 0.0}, kStepsToRoll / 3).observation;
  EXPECT_GT(observation.vx_mm_s, 0.0);
  EXPECT_LT(std::abs(observation.vy_mm_s), observation.vx_mm_s);
}

TrainEnvConfig always_long_occlusions() {
  TrainEnvConfig config = default_config();
  config.occlusion_rate_per_s = kAlwaysPerS;
  config.occlusion_min_ms = kLongerThanLostTimeoutMs;
  config.occlusion_max_ms = kLongerThanLostTimeoutMs;
  return config;
}

TEST(TrainEnv, OcclusionNearAWallIsBridgedThenTheBallIsLostAndFoundAgain) {
  TrainEnv env(always_long_occlusions(), mazes_dir());
  env.reset(1, options_for(room(), false));
  std::vector<TrainStepResult> into_wall;
  std::vector<TrainStepResult> away_from_wall;
  for (int i = 0; i < kStepsToRoll; ++i) {
    into_wall.push_back(env.step({env.config().max_tilt_deg, 0.0}));
  }
  for (int i = 0; i < kStepsToRoll; ++i) {
    away_from_wall.push_back(env.step({-env.config().max_tilt_deg / 4.0, 0.0}));
  }
  bool bridged = false;
  bool lost = false;
  for (const TrainStepResult& result : into_wall) {
    bridged = bridged || (result.observation.is_visible && result.observation.is_predicted);
    if (!result.observation.is_visible) {
      lost = true;
      // vision/ball: velocity 0 while not visible; plan/route: invalid, so no distance (C.5)
      EXPECT_EQ(result.observation.vx_mm_s, 0.0);
      EXPECT_EQ(result.observation.vy_mm_s, 0.0);
      EXPECT_FALSE(result.info.distance_to_exit_cells.has_value());
      EXPECT_TRUE(result.info.target_points_mm.empty());
      EXPECT_FALSE(result.info.is_on_exit);
    }
  }
  EXPECT_TRUE(bridged);
  EXPECT_TRUE(lost);
  EXPECT_TRUE(std::any_of(away_from_wall.begin(), away_from_wall.end(), [](const TrainStepResult& result) {
    return result.observation.is_visible && !result.observation.is_predicted;
  }));
}

TEST(TrainEnv, ResetForgetsALostBall) {
  TrainEnv env(always_long_occlusions(), mazes_dir());
  env.reset(1, options_for(room(), false));
  EXPECT_FALSE(roll(env, {env.config().max_tilt_deg, 0.0}).observation.is_visible);
  const TrainObservation observation = env.reset(1, options_for(room(), false)).observation;
  EXPECT_TRUE(observation.is_visible);
  EXPECT_FALSE(observation.is_predicted);
}

TEST(TrainEnv, ADroppedFrameMakesTheStepLastTwoFramePeriods) {
  std::vector<double> distances_mm;
  for (const double chance : {0.0, 1.0}) {
    TrainEnvConfig config = default_config();
    config.frame_drop_chance = chance;
    TrainEnv env(config, mazes_dir());
    const double start_x_mm = env.reset(1, options_for(corridor(), false)).observation.x_mm;
    const double end_x_mm = roll(env, {env.config().max_tilt_deg, 0.0}, kStepsToRoll / 3).observation.x_mm;
    distances_mm.push_back(end_x_mm - start_x_mm);
  }
  EXPECT_GT(distances_mm[1], distances_mm[0]);
}

TEST(TrainEnv, BadOcclusionRangeIsRefused) {
  TrainEnvConfig config = default_config();
  config.occlusion_min_ms = 100.0;
  config.occlusion_max_ms = 50.0;
  EXPECT_THROW(TrainEnv(config, mazes_dir()), std::invalid_argument);
  config.occlusion_min_ms = 0.0;
  EXPECT_THROW(TrainEnv(config, mazes_dir()), std::invalid_argument);
}

TEST(TrainEnv, BallStaysInsideTheMazeWithRandomActions) {
  TrainEnv env(default_config(), mazes_dir());
  TrainRandom actions(317);
  const double limit_deg = env.config().max_tilt_deg;
  for (std::uint64_t seed = 0; seed < 3; ++seed) {
    env.reset(seed, options_for(room(), true));
    for (int i = 0; i < kRandomSteps; ++i) {
      const TrainStepResult result =
          env.step({actions.uniform(-limit_deg, limit_deg), actions.uniform(-limit_deg, limit_deg)});
      ASSERT_TRUE(result.info.cell.has_value()) << "seed " << seed << " step " << i;
    }
  }
}

TEST(TrainEnv, MazeLargerThanThePlateIsRefused) {
  // The same 3 x 3 room, centred on the origin, with cells of kTooLargeCellMm.
  const MazeGrid large = open_maze(3, 3, Cell{1, 1}, Cell{2, 2}, kTooLargeCellMm);
  ASSERT_TRUE(large.validate());
  TrainEnv env(default_config(), mazes_dir());
  try {
    env.reset(1, options_for(large, true));
    FAIL() << "a maze larger than the plate was accepted";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("does not fit"), std::string::npos);
  }
}

TEST(TrainEnv, MazeThatIsNotValidIsRefused) {
  Json maze_file = room().to_json();
  maze_file["walls"][0][0] = 0;  // opens the south-west corner of the border
  TrainEnv env(default_config(), mazes_dir());
  EXPECT_THROW(env.reset(1, options_for(MazeGrid::from_json(maze_file), true)), std::invalid_argument);
}

TEST(TrainEnv, StepBeforeResetIsRefused) {
  TrainEnv env(default_config(), mazes_dir());
  EXPECT_THROW(env.step({0.0, 0.0}), std::runtime_error);
}

TEST(TrainEnv, AFailedResetLeavesNoEpisodeToStep) {
  Json maze_file = room().to_json();
  maze_file["walls"][0][0] = 0;  // opens the south-west corner of the border
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(room(), true));
  env.step({0.0, 0.0});
  EXPECT_THROW(env.reset(1, options_for(MazeGrid::from_json(maze_file), true)), std::invalid_argument);
  EXPECT_THROW(env.step({0.0, 0.0}), std::runtime_error);
  env.reset(1, options_for(room(), true));  // a good reset starts a new episode
  EXPECT_NO_THROW(env.step({0.0, 0.0}));
}

TEST(TrainEnv, CloseTwiceDoesNothingTheSecondTimeAndAClosedEnvIsRefused) {
  TrainEnv env(default_config(), mazes_dir());
  env.reset(1, options_for(room(), true));
  env.close();
  env.close();
  EXPECT_THROW(env.step({0.0, 0.0}), std::runtime_error);
  EXPECT_THROW(env.reset(1, options_for(room(), true)), std::runtime_error);
}

// ------------------------------------------------------------------ PlateWorld

// Hit speed and the speed back from the east wall (mm/s) for a ball rolling in at max tilt.
std::pair<double, double> wall_bounce(double restitution) {
  const TrainEnvConfig config = default_config();
  EpisodeParams params = nominal_episode_params(config, kCellSizeMm);
  params.restitution = restitution;
  const MazeGrid maze = room();
  PlateWorld world;
  world.build(maze, config, params);
  const double contact_x_mm = kCellSizeMm * 1.5 - maze.wall_thickness_mm() / 2.0 - kBallDiameterMm / 2.0;
  world.place_ball(contact_x_mm - kWallFaceGapMm, 0.0);
  world.set_tilt(config.max_tilt_deg, 0.0);
  double fastest_in_mm_s = 0.0;
  double fastest_back_mm_s = 0.0;
  for (int i = 0; i < kTwoSecondsOfPhysics; ++i) {
    world.step();
    const double vx_mm_s = world.ball_velocity_mm_s()[0];
    fastest_in_mm_s = std::max(fastest_in_mm_s, vx_mm_s);
    fastest_back_mm_s = std::max(fastest_back_mm_s, -vx_mm_s);
  }
  return {fastest_in_mm_s, fastest_back_mm_s};
}

// SimulatedVision on its own: the measurement noise and the length of an occlusion (not checked in Python either).

// Near the east border wall of room(): the gap to the wall face is below occlusion_wall_gap_mm.
std::array<double, 2> near_east_wall(const MazeGrid& maze, const TrainEnvConfig& config) {
  const double face_x_mm =
      maze.cell_centre_mm(Cell{1, 2}).x_mm + maze.cell_size_mm() / 2.0 - maze.wall_thickness_mm() / 2.0;
  return {face_x_mm - maze.ball_diameter_mm() / 2.0 - config.occlusion_wall_gap_mm / 2.0, 0.0};
}

TEST(SimulatedVision, MeasurementNoiseHasTheEpisodeSpread) {
  const MazeGrid maze = room();
  const std::vector<WallSegment> walls = wall_segments(maze);
  const std::array<double, 2> centre_mm{0.0, 0.0};  // far from every wall, so no occlusion
  for (const double noise_std_mm : {0.0, kNoiseStdMm}) {
    SimulatedVision vision(default_config());
    TrainRandom random(1);
    vision.reset(maze, walls, noise_std_mm, random);
    std::vector<double> errors_mm;
    for (int frame = 0; frame < kNoiseFrames; ++frame) {
      vision.see(centre_mm, frame * kFramePeriodS, frame == 0 ? 0.0 : kFramePeriodS);
      ASSERT_TRUE(vision.measured_mm().has_value());
      errors_mm.push_back((*vision.measured_mm())[0] - centre_mm[0]);
      errors_mm.push_back((*vision.measured_mm())[1] - centre_mm[1]);
    }
    double sum = 0.0;
    double sum_of_squares = 0.0;
    for (const double error : errors_mm) {
      sum += error;
      sum_of_squares += error * error;
    }
    const auto count = static_cast<double>(errors_mm.size());
    const double mean = sum / count;
    const double spread = std::sqrt(sum_of_squares / count - mean * mean);
    EXPECT_NEAR(mean, 0.0, kNoiseStdMm * kSpreadTolerance);
    EXPECT_NEAR(spread, noise_std_mm, kNoiseStdMm * kSpreadTolerance);
  }
}

TEST(SimulatedVision, AnOcclusionLastsBetweenTheShortestAndLongestTime) {
  TrainEnvConfig config = default_config();
  config.occlusion_rate_per_s = kAlwaysPerS;
  config.occlusion_min_ms = kShortestOcclusionMs;
  config.occlusion_max_ms = kLongestOcclusionMs;
  const MazeGrid maze = room();
  const std::vector<WallSegment> walls = wall_segments(maze);
  SimulatedVision vision(config);
  TrainRandom random(1);
  vision.reset(maze, walls, 0.0, random);
  const std::array<double, 2> near_wall_mm = near_east_wall(maze, config);
  const std::array<double, 2> centre_mm{0.0, 0.0};
  double t_s = 0.0;
  vision.see(near_wall_mm, t_s, 0.0);  // the first frame never starts an occlusion
  ASSERT_TRUE(vision.measured_mm().has_value());
  std::vector<double> lengths_ms;
  for (int occlusion = 0; occlusion < kOcclusions; ++occlusion) {
    t_s += kFramePeriodS;
    vision.see(near_wall_mm, t_s, kFramePeriodS);  // starts one at once (rate kAlwaysPerS)
    ASSERT_FALSE(vision.measured_mm().has_value());
    const double start_s = t_s;
    do {  // away from the wall no new occlusion starts, so the ball comes back when this one ends
      t_s += kFramePeriodS;
      vision.see(centre_mm, t_s, kFramePeriodS);
    } while (!vision.measured_mm().has_value());
    lengths_ms.push_back((t_s - start_s) * 1000.0);
  }
  for (const double length_ms : lengths_ms) {
    EXPECT_GE(length_ms, kShortestOcclusionMs);  // hidden for every frame before start + length
    EXPECT_LE(length_ms, kLongestOcclusionMs + kFramePeriodS * 1000.0);
  }
  const auto [shortest, longest] = std::minmax_element(lengths_ms.begin(), lengths_ms.end());
  EXPECT_GT(*longest - *shortest, kFramePeriodS * 1000.0);  // the length is drawn, not fixed
}

TEST(PlateWorld, SlowWallHitBouncesWithRestitution) {
  const auto [hit_mm_s, back_with_restitution_mm_s] = wall_bounce(default_config().restitution.nominal);
  const double back_without_restitution_mm_s = wall_bounce(0.0).second;
  EXPECT_LT(hit_mm_s, kDefaultRestitutionSpeedMmS);
  EXPECT_GT(back_with_restitution_mm_s, kBounceSpeedMmS);
  EXPECT_LT(back_without_restitution_mm_s, kBounceSpeedMmS);
}

TEST(PlateWorld, EveryWallIsBuiltOnce) {
  const TrainEnvConfig config = default_config();
  const MazeGrid maze = room();
  PlateWorld world;
  world.build(maze, config, nominal_episode_params(config, kCellSizeMm));
  EXPECT_EQ(world.walls().size(), 12U);  // 3 x 3 room: 3 walls on each side
}

TEST(PlateWorld, BallNeedsBuild) {
  PlateWorld world;
  EXPECT_THROW(world.place_ball(0.0, 0.0), std::logic_error);
  EXPECT_THROW(world.step(), std::logic_error);
  EXPECT_THROW(static_cast<void>(world.ball_position_mm()), std::logic_error);
}

TEST(PlateWorld, LevelPlateGivesStraightDownGravity) {
  const std::array<double, 3> gravity = gravity_in_plate_frame_m_s2(0.0, 0.0);
  EXPECT_EQ(gravity[0], 0.0);
  EXPECT_EQ(gravity[1], 0.0);
  EXPECT_EQ(gravity[2], -9.81);
  EXPECT_GT(gravity_in_plate_frame_m_s2(2.0, 0.0)[0], 0.0);  // D4: tilt_x > 0 rolls the ball to +x
  EXPECT_GT(gravity_in_plate_frame_m_s2(0.0, 2.0)[1], 0.0);  // D4: tilt_y > 0 rolls the ball to +y
}

// ------------------------------------------------------------------ TrainEnvConfig

class TrainEnvConfigFile : public ::testing::Test {
 protected:
  void SetUp() override {
    std::ifstream file(config_path(), std::ios::binary);
    data_ = Json::parse(file);
    path_ = std::filesystem::temp_directory_path() /
            ("ondos_train_env_config_" + std::to_string(std::random_device{}()) + ".json");
  }
  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  TrainEnvConfig load(const Json& data) {
    std::ofstream(path_, std::ios::binary) << data.dump();
    return load_train_env_config(path_);
  }

  Json data_;
  std::filesystem::path path_;
};

TEST_F(TrainEnvConfigFile, TheRepositoryFileLoads) {
  const TrainEnvConfig config = load(data_);
  EXPECT_DOUBLE_EQ(config.max_tilt_deg, data_.at("max_tilt_deg").at("value").get<double>());
  EXPECT_DOUBLE_EQ(config.latency_ms.random_max, data_.at("latency_ms").at("random_max").get<double>());
  EXPECT_EQ(config.exit_hold_frames, data_.at("exit_hold_frames").at("value").get<int>());
}

TEST_F(TrainEnvConfigFile, MissingFieldIsRefused) {
  data_.erase("time_limit_s");
  EXPECT_THROW(load(data_), std::invalid_argument);
}

TEST_F(TrainEnvConfigFile, UnknownFieldIsRefused) {
  data_["time_limit"] = Json{{"value", 1.0}};
  EXPECT_THROW(load(data_), std::invalid_argument);
}

TEST_F(TrainEnvConfigFile, FieldOfTheWrongKindIsRefused) {
  Json value_for_range = data_;
  value_for_range["latency_ms"] = Json{{"value", 100.0}};
  EXPECT_THROW(load(value_for_range), std::invalid_argument);
  Json range_for_value = data_;
  range_for_value["max_tilt_deg"] = Json{{"nominal", 4.0}, {"random_min", 3.0}, {"random_max", 5.0}};
  EXPECT_THROW(load(range_for_value), std::invalid_argument);
  Json text_for_number = data_;
  text_for_number["max_tilt_deg"]["value"] = "4";
  EXPECT_THROW(load(text_for_number), std::invalid_argument);
  Json fraction_for_count = data_;
  fraction_for_count["exit_hold_frames"]["value"] = 1.5;
  EXPECT_THROW(load(fraction_for_count), std::invalid_argument);
}

TEST_F(TrainEnvConfigFile, CommentIsSkipped) {
  data_.erase("$comment");
  EXPECT_NO_THROW(load(data_));
}

TEST_F(TrainEnvConfigFile, FileThatIsNotJsonIsRefused) {
  std::ofstream(path_, std::ios::binary) << "{ not json";
  EXPECT_THROW(load_train_env_config(path_), std::runtime_error);
  EXPECT_THROW(load_train_env_config(path_.string() + ".missing"), std::runtime_error);
}

// ------------------------------------------------------------------ TrainRandom

TEST(TrainRandom, SameSeedGivesTheSameNumbers) {
  TrainRandom a(42);
  TrainRandom b(42);
  for (int i = 0; i < 100; ++i) {
    EXPECT_EQ(a.unit(), b.unit());
    EXPECT_EQ(a.normal(1.0, 2.0), b.normal(1.0, 2.0));
    EXPECT_EQ(a.index(7), b.index(7));
  }
}

TEST(TrainRandom, ValuesStayInTheirRanges) {
  TrainRandom random(1);
  for (int i = 0; i < 10000; ++i) {
    const double unit = random.unit();
    EXPECT_GE(unit, 0.0);
    EXPECT_LT(unit, 1.0);
    const double value = random.uniform(-0.25, 0.25);
    EXPECT_GE(value, -0.25);
    EXPECT_LT(value, 0.25);
    EXPECT_LT(random.index(6), 6U);
  }
  EXPECT_EQ(random.uniform(3.0, 3.0), 3.0);
  EXPECT_EQ(random.normal(5.0, 0.0), 5.0);
  EXPECT_THROW(random.index(0), std::invalid_argument);
}

TEST(TrainRandom, NormalValuesHaveTheGivenMeanAndSpread) {
  TrainRandom random(2);
  constexpr int kCount = 20000;
  double sum = 0.0;
  double sum_of_squares = 0.0;
  for (int i = 0; i < kCount; ++i) {
    const double value = random.normal(1.0, 2.0);
    sum += value;
    sum_of_squares += value * value;
  }
  const double mean = sum / kCount;
  const double spread = std::sqrt(sum_of_squares / kCount - mean * mean);
  EXPECT_NEAR(mean, 1.0, 0.05);
  EXPECT_NEAR(spread, 2.0, 0.05);
}

}  // namespace
}  // namespace ondos::auto_controller
