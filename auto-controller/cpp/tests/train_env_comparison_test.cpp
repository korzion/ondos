// Comparison test (CONTRIBUTING, C++ port): the C++ TrainEnv family gets the same inputs as the Python classes did
// and must give the same outputs (tests/golden/train_env/README.md).
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <fstream>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

#include "ondos/auto_controller/plate_world.h"
#include "ondos/auto_controller/tilt_actuator.h"
#include "ondos/auto_controller/train_env.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/wall_segment.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {
namespace {

// Counts given in tests/golden/train_env/README.md: a golden file with fewer cases must not pass.
constexpr std::size_t kGoldenGravityCount = 20;
constexpr std::size_t kGoldenWallMazeCount = 8;
constexpr std::size_t kGoldenActuatorCaseCount = 2;

Json load_golden() {
  std::ifstream file(std::string(ONDOS_TRAIN_ENV_GOLDEN_DIR) + "/python_train_env_golden.json");
  return Json::parse(file);
}

const Json& golden() {
  static const Json kGolden = load_golden();
  return kGolden;
}

std::filesystem::path mazes_dir() { return std::filesystem::path(ONDOS_REPO_DIR) / "shared" / "mazes"; }

// The config of the golden data: these values of the file were changed later (#322, #442).
TrainEnvConfig default_config() {
  TrainEnvConfig config = load_train_env_config(std::filesystem::path(ONDOS_REPO_DIR) / "auto-controller" / "ai" /
                                                "config" / "train_env.json");
  const Json& golden_config = golden().at("config");
  config.max_tilt_deg = golden_config.at("max_tilt_deg").get<double>();
  const auto golden_parameter = [&](const char* name) {
    const Json& value = golden_config.at(name);
    return RandomisedParameter{value.at("nominal").get<double>(), value.at("random_min").get<double>(),
                               value.at("random_max").get<double>()};
  };
  config.latency_ms = golden_parameter("latency_ms");
  config.noise_std_mm = golden_parameter("noise_std_mm");
  config.time_penalty_per_s = golden_config.at("time_penalty_per_s").get<double>();
  config.tilt_change_penalty_per_deg2 = golden_config.at("tilt_change_penalty_per_deg2").get<double>();
  return config;
}

MazeGrid maze_from(const Json& reference) {
  if (reference.contains("file")) {
    return MazeGrid::load(mazes_dir() / reference.at("file").get<std::string>());
  }
  return MazeGrid::from_json(reference.at("json"));
}

// A config value as Python's to_dict gives it: a number or {nominal, random_min, random_max}.
void expect_same_numbers(const Json& expected, const Json& actual, const std::string& where) {
  if (expected.is_number()) {
    ASSERT_TRUE(actual.is_number()) << where;
    EXPECT_DOUBLE_EQ(actual.get<double>(), expected.get<double>()) << where;
    return;
  }
  if (expected.is_array()) {
    ASSERT_TRUE(actual.is_array()) << where;
    ASSERT_EQ(actual.size(), expected.size()) << where;
    for (std::size_t i = 0; i < expected.size(); ++i) {
      expect_same_numbers(expected[i], actual[i], where + "[" + std::to_string(i) + "]");
    }
    return;
  }
  ASSERT_TRUE(expected.is_object()) << where;
  ASSERT_TRUE(actual.is_object()) << where;
  ASSERT_EQ(actual.size(), expected.size()) << where;
  for (const auto& item : expected.items()) {
    ASSERT_TRUE(actual.contains(item.key())) << where << "." << item.key();
    expect_same_numbers(item.value(), actual.at(item.key()), where + "." + item.key());
  }
}

TEST(TrainEnvConfigComparison, SameValuesAsPythonToDict) {
  expect_same_numbers(golden().at("config"), to_json(default_config()), "config");
}

TEST(PlateWorldComparison, SameGravityAsPython) {
  const Json& cases = golden().at("gravity");
  ASSERT_EQ(cases.size(), kGoldenGravityCount);
  for (const Json& row : cases) {
    const std::array<double, 3> gravity = gravity_in_plate_frame_m_s2(row.at(0).get<double>(), row.at(1).get<double>());
    for (std::size_t axis = 0; axis < gravity.size(); ++axis) {
      EXPECT_DOUBLE_EQ(gravity[axis], row.at(2 + axis).get<double>()) << row.dump();
    }
  }
}

TEST(WallSegmentComparison, SameWallsInTheSameOrderAsPython) {
  const Json& cases = golden().at("walls");
  ASSERT_EQ(cases.size(), kGoldenWallMazeCount);
  for (const Json& item : cases) {
    const std::vector<WallSegment> walls = wall_segments(maze_from(item.at("maze")));
    const Json& expected = item.at("walls");
    ASSERT_EQ(walls.size(), expected.size()) << item.at("maze").dump();
    for (std::size_t i = 0; i < walls.size(); ++i) {
      EXPECT_EQ(walls[i].is_along_x, expected[i].at(0).get<bool>()) << i;
      EXPECT_DOUBLE_EQ(walls[i].centre_x_mm, expected[i].at(1).get<double>()) << i;
      EXPECT_DOUBLE_EQ(walls[i].centre_y_mm, expected[i].at(2).get<double>()) << i;
    }
  }
}

TEST(TiltActuatorComparison, SameTiltAsPython) {
  const Json& cases = golden().at("tilt_actuator");
  ASSERT_EQ(cases.size(), kGoldenActuatorCaseCount);
  for (const Json& item : cases) {
    TiltActuator actuator(item.at("max_tilt_speed_deg_s").get<double>(), item.at("latency_s").get<double>());
    std::size_t advances = 0;
    for (const Json& op : item.at("ops")) {
      if (op.at(0) == "command") {
        actuator.command(op.at(1).get<double>(), {op.at(2).get<double>(), op.at(3).get<double>()});
        continue;
      }
      actuator.advance(op.at(1).get<double>(), op.at(2).get<double>());
      EXPECT_DOUBLE_EQ(actuator.tilt_deg()[0], op.at(3).get<double>()) << advances;
      EXPECT_DOUBLE_EQ(actuator.tilt_deg()[1], op.at(4).get<double>()) << advances;
      ++advances;
    }
    EXPECT_GT(advances, 0U);
  }
}

// The ball path is compared only where Bullet uses the same floating-point arithmetic as PyBullet. vcpkg builds
// Bullet on MSVC with /fp:fast (Bullet's own default, USE_MSVC_FAST_FLOATINGPOINT), so there the solver rounds
// differently and the path drifts away from PyBullet's after wall contacts (README.md, Tolerance). The Linux job
// compares it; on MSVC these two tests are skipped and say why.
#if defined(_MSC_VER)

constexpr char kMsvcSkipReason[] =
    "vcpkg builds Bullet on MSVC with /fp:fast, so the ball path is compared with PyBullet's on Linux only "
    "(tests/golden/train_env/README.md, Tolerance)";

TEST(PlateWorldComparison, SameBallPathAndWallContactsAsPyBullet) { GTEST_SKIP() << kMsvcSkipReason; }

TEST(TrainEnvComparison, SameEpisodesAsPythonOnTheDeterministicPath) { GTEST_SKIP() << kMsvcSkipReason; }

#else

constexpr std::size_t kGoldenPlateWorldCaseCount = 3;
constexpr std::size_t kGoldenEpisodeCount = 5;
// gcc on Linux gives the same numbers as PyBullet; the tolerance allows for the last bits only (README.md, Tolerance).
constexpr double kPhysicsToleranceMm = 1e-6;  // also mm/s and deg
constexpr double kRewardTolerance = 1e-8;
constexpr double kTimeToleranceS = 1e-12;
// A step longer than this many frame periods ran a dropped frame (two periods) instead of one.
constexpr double kDroppedFrameFactor = 1.5;

std::optional<Cell> cell_from(const Json& value) {
  if (value.is_null()) {
    return std::nullopt;
  }
  return Cell{value.at("row").get<int>(), value.at("col").get<int>()};
}

using ContactRow = std::tuple<bool, double, double, double, double>;

TEST(PlateWorldComparison, SameBallPathAndWallContactsAsPyBullet) {
  const TrainEnvConfig config = default_config();
  const Json& cases = golden().at("plate_world");
  ASSERT_EQ(cases.size(), kGoldenPlateWorldCaseCount);
  std::size_t contact_count = 0;
  for (const Json& item : cases) {
    const MazeGrid maze = maze_from(item.at("maze"));
    EpisodeParams params = nominal_episode_params(config, maze.cell_size_mm());
    params.friction_coeff = item.at("friction_coeff").get<double>();
    params.restitution = item.at("restitution").get<double>();
    PlateWorld world;
    world.build(maze, config, params);
    world.place_ball(item.at("start_mm").at(0).get<double>(), item.at("start_mm").at(1).get<double>());
    std::size_t step = 0;
    for (const Json& row : item.at("steps")) {
      world.set_tilt(row.at(0).get<double>(), row.at(1).get<double>());
      const std::vector<WallContact> contacts = world.step();
      const std::array<double, 2> position_mm = world.ball_position_mm();
      const std::array<double, 2> velocity_mm_s = world.ball_velocity_mm_s();
      ASSERT_NEAR(position_mm[0], row.at(2).get<double>(), kPhysicsToleranceMm) << "step " << step;
      ASSERT_NEAR(position_mm[1], row.at(3).get<double>(), kPhysicsToleranceMm) << "step " << step;
      ASSERT_NEAR(velocity_mm_s[0], row.at(4).get<double>(), kPhysicsToleranceMm) << "step " << step;
      ASSERT_NEAR(velocity_mm_s[1], row.at(5).get<double>(), kPhysicsToleranceMm) << "step " << step;
      std::vector<ContactRow> actual;
      for (const WallContact& contact : contacts) {
        actual.emplace_back(contact.wall.is_along_x, contact.wall.centre_x_mm, contact.wall.centre_y_mm,
                            contact.velocity_before_mm_s[0], contact.velocity_before_mm_s[1]);
      }
      std::sort(actual.begin(), actual.end());
      const Json& expected = row.at(6);
      ASSERT_EQ(actual.size(), expected.size()) << "step " << step;
      for (std::size_t i = 0; i < actual.size(); ++i) {
        EXPECT_EQ(std::get<0>(actual[i]), expected[i].at(0).get<bool>());
        EXPECT_DOUBLE_EQ(std::get<1>(actual[i]), expected[i].at(1).get<double>());
        EXPECT_DOUBLE_EQ(std::get<2>(actual[i]), expected[i].at(2).get<double>());
        EXPECT_NEAR(std::get<3>(actual[i]), expected[i].at(3).get<double>(), kPhysicsToleranceMm);
        EXPECT_NEAR(std::get<4>(actual[i]), expected[i].at(4).get<double>(), kPhysicsToleranceMm);
      }
      contact_count += actual.size();
      ++step;
    }
  }
  EXPECT_GT(contact_count, 0U);  // the cases must hit walls, or the contact rule is not compared
}

void expect_ball_row(const TrainObservation& observation, const Json& row, const std::string& where) {
  const Json& ball = row.at("ball");
  EXPECT_NEAR(observation.x_mm, ball.at(0).get<double>(), kPhysicsToleranceMm) << where;
  EXPECT_NEAR(observation.y_mm, ball.at(1).get<double>(), kPhysicsToleranceMm) << where;
  EXPECT_NEAR(observation.vx_mm_s, ball.at(2).get<double>(), kPhysicsToleranceMm) << where;
  EXPECT_NEAR(observation.vy_mm_s, ball.at(3).get<double>(), kPhysicsToleranceMm) << where;
  EXPECT_EQ(observation.is_visible, ball.at(4).get<bool>()) << where;
  EXPECT_EQ(observation.is_predicted, ball.at(5).get<bool>()) << where;
  const Json& tilt = row.at("tilt_deg");
  EXPECT_DOUBLE_EQ(observation.tilt_x_deg, tilt.at(0).get<double>()) << where;
  EXPECT_DOUBLE_EQ(observation.tilt_y_deg, tilt.at(1).get<double>()) << where;
  EXPECT_EQ(observation.applied_tilt_x_deg, observation.tilt_x_deg) << where;
  EXPECT_EQ(observation.applied_tilt_y_deg, observation.tilt_y_deg) << where;
}

void expect_points(const std::vector<BoardPoint>& points, const Json& expected, const std::string& where) {
  ASSERT_EQ(points.size(), expected.size()) << where;
  for (std::size_t i = 0; i < points.size(); ++i) {
    EXPECT_DOUBLE_EQ(points[i].x_mm, expected[i].at(0).get<double>()) << where;
    EXPECT_DOUBLE_EQ(points[i].y_mm, expected[i].at(1).get<double>()) << where;
  }
}

TEST(TrainEnvComparison, SameEpisodesAsPythonOnTheDeterministicPath) {
  const Json& episodes = golden().at("episodes");
  ASSERT_EQ(episodes.size(), kGoldenEpisodeCount);
  bool any_terminated = false;
  bool any_truncated = false;
  bool any_dropped_frame = false;
  std::size_t wall_hit_count = 0;
  for (std::size_t number = 0; number < episodes.size(); ++number) {
    const Json& episode = episodes[number];
    TrainEnvConfig config = default_config();
    const Json& changes = episode.at("config_changes");
    config.noise_std_mm.nominal = changes.at("noise_std_mm_nominal").get<double>();
    config.occlusion_rate_per_s = changes.at("occlusion_rate_per_s").get<double>();
    config.frame_drop_chance = changes.at("frame_drop_chance").get<double>();
    if (changes.contains("time_limit_s")) {
      config.time_limit_s = changes.at("time_limit_s").get<double>();
    }
    if (changes.contains("tilt_offset_deg_nominal")) {
      config.tilt_offset_deg.nominal = changes.at("tilt_offset_deg_nominal").get<double>();
    }
    if (changes.contains("start_offset_cells_nominal")) {
      config.start_offset_cells.nominal = changes.at("start_offset_cells_nominal").get<double>();
    }
    if (changes.contains("step_dt_s_nominal")) {
      config.step_dt_s.nominal = changes.at("step_dt_s_nominal").get<double>();
    }
    TrainEnv env(config, mazes_dir());
    TrainResetOptions options;
    options.maze = maze_from(episode.at("maze"));
    options.randomize = false;
    const TrainResetResult reset = env.reset(1, options);
    const std::string episode_name = "episode " + std::to_string(number);
    expect_ball_row(reset.observation, episode.at("reset"), episode_name + " reset");
    expect_same_numbers(episode.at("reset").at("env_params"), reset.info.env_params, episode_name + " env_params");
    expect_points(reset.info.target_points_mm, episode.at("reset").at("target_points_mm"), episode_name + " reset");

    std::size_t step = 0;
    double previous_time_s = 0.0;
    for (const Json& row : episode.at("steps")) {
      const std::string where = episode_name + " step " + std::to_string(step);
      const TrainStepResult result =
          env.step({row.at("action_deg").at(0).get<double>(), row.at("action_deg").at(1).get<double>()});
      expect_ball_row(result.observation, row, where);
      // time_s is the same sum of physics steps in both languages, so it must be equal; frame_dt_s is the step's
      // share of it (physics steps times the physics period), equal up to the rounding of the sum.
      const double time_s = row.at("time_s").get<double>();
      EXPECT_EQ(result.info.time_s, time_s) << where;
      EXPECT_NEAR(result.info.frame_dt_s, time_s - previous_time_s, kTimeToleranceS) << where;
      const double step_dt_s = reset.info.env_params.at("step_dt_s").get<double>();
      any_dropped_frame = any_dropped_frame || result.info.frame_dt_s > kDroppedFrameFactor * step_dt_s;
      previous_time_s = time_s;
      EXPECT_NEAR(result.reward, row.at("reward").get<double>(), kRewardTolerance) << where;
      ASSERT_EQ(result.terminated, row.at("terminated").get<bool>()) << where;
      ASSERT_EQ(result.truncated, row.at("truncated").get<bool>()) << where;
      EXPECT_EQ(result.info.cell, cell_from(row.at("cell"))) << where;
      const Json& distance = row.at("distance_to_exit_cells");
      EXPECT_EQ(result.info.distance_to_exit_cells,
                distance.is_null() ? std::nullopt : std::optional<int>(distance.get<int>()))
          << where;
      EXPECT_EQ(result.info.is_on_exit, row.at("is_on_exit").get<bool>()) << where;
      expect_points(result.info.target_points_mm, row.at("target_points_mm"), where);

      std::vector<TrainWallHit> hits = result.info.wall_hits;
      std::sort(hits.begin(), hits.end(), [](const TrainWallHit& a, const TrainWallHit& b) {
        return std::make_tuple(std::string(msg::to_string(a.wall_side)), a.impact_speed_mm_s) <
               std::make_tuple(std::string(msg::to_string(b.wall_side)), b.impact_speed_mm_s);
      });
      const Json& expected_hits = row.at("wall_hits");
      ASSERT_EQ(hits.size(), expected_hits.size()) << where;
      for (std::size_t i = 0; i < hits.size(); ++i) {
        const Json& hit = expected_hits[i];
        const std::optional<Cell> cell =
            hit.at(0).is_null() ? std::nullopt : std::optional<Cell>(Cell{hit.at(0).get<int>(), hit.at(1).get<int>()});
        EXPECT_EQ(hits[i].cell, cell) << where;
        EXPECT_EQ(msg::to_string(hits[i].wall_side), hit.at(2).get<std::string>()) << where;
        EXPECT_NEAR(hits[i].impact_speed_mm_s, hit.at(3).get<double>(), kPhysicsToleranceMm) << where;
      }
      wall_hit_count += hits.size();
      any_terminated = any_terminated || result.terminated;
      any_truncated = any_truncated || result.truncated;
      ++step;
    }
  }
  // The episodes must cover the end of an episode both ways and wall hits, or those rules are not compared.
  EXPECT_TRUE(any_terminated);
  EXPECT_TRUE(any_truncated);
  EXPECT_TRUE(any_dropped_frame);
  EXPECT_GT(wall_hit_count, 0U);
}

#endif  // defined(_MSC_VER)

}  // namespace
}  // namespace ondos::auto_controller
