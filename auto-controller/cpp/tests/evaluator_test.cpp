// Unit tests of the Evaluator and play_episode (D.5), ported from auto-controller/ai/tests/test_evaluator.py and
// test_model_env.py; the targets other than the exit are new in C++ and have their own tests here.
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/episode_player.h"
#include "ondos/auto_controller/evaluator.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {
namespace {

namespace fs = std::filesystem;

constexpr PidGains kDefaultGains{0.05, 0.05, 0.02, 2.0};  // of fixtures/D-T2: damped, so the ball stops on a target
constexpr PidGains kNoGains{0.0, 0.0, 0.0, 2.0};
constexpr PidGains kStrongIntegral{0.05, 1.0, 0.0, 2.0};
constexpr PidGains kStrong{1.0, 0.0, 0.0, 2.0};
constexpr double kLittleOverS = 0.01;  // less than one frame period
constexpr double kLittleUnderS = 0.1;  // more than a step with a dropped frame (two periods of 1/30 s)
constexpr double kFramePeriodS = 0.02;  // of the scripted episodes
constexpr char kModelVersion[] = "bc-20261201-1";

fs::path repo_dir() { return fs::path(ONDOS_REPO_DIR); }
fs::path models_dir() { return repo_dir() / "auto-controller" / "ai" / "models"; }
TrainEnvConfig default_config() {
  return load_train_env_config(repo_dir() / "auto-controller" / "ai" / "config" / "train_env.json");
}
TrainEnvConfig config_with_limit(double time_limit_s) {
  TrainEnvConfig config = default_config();
  config.time_limit_s = time_limit_s;
  return config;
}

// A corridor of 4 cells along +x with these walls: start at the west end, exit at the east end.
constexpr int kSides = kWallNorth | kWallSouth;
MazeGrid corridor(const std::array<int, 4>& walls = {kSides | kWallWest, kSides, kSides, kSides | kWallEast}) {
  return MazeGrid::from_json(Json{{"maze_id", "corridor"},
                                  {"cell_size_mm", 25.0},
                                  {"rows", 1},
                                  {"cols", 4},
                                  {"origin_x_mm", -50.0},
                                  {"origin_y_mm", -12.5},
                                  {"walls", Json::array({walls})},
                                  {"wall_thickness_mm", 2.0},
                                  {"wall_height_mm", 10.0},
                                  {"start_cell", {{"row", 0}, {"col", 0}}},
                                  {"exit_cell", {{"row", 0}, {"col", 3}}},
                                  {"exit_x_mm", 37.5},
                                  {"exit_y_mm", 0.0},
                                  {"exit_radius_mm", 8.0},
                                  {"ball_diameter_mm", 14.0}});
}

MazeGrid demo_maze() { return MazeGrid::load(repo_dir() / "shared" / "mazes" / "demo.json"); }

PIDController pid(const PidGains& gains) { return {gains, default_config().max_tilt_deg}; }

RunResult play_one(const Evaluator& evaluator, const PIDController& controller, const Scenario& scenario) {
  return evaluator.run(controller, {scenario}).at(0);
}

RunResult run_result(bool reached_exit, double time_s, std::size_t wall_hits, double tilt_change_deg) {
  RunResult run;
  run.reached_exit = reached_exit;
  run.time_s = time_s;
  run.wall_hits = wall_hits;
  run.tilt_change_deg = tilt_change_deg;
  return run;
}

void expect_same(const RunResult& a, const RunResult& b) {
  EXPECT_EQ(a.maze_id, b.maze_id);
  EXPECT_EQ(a.seed, b.seed);
  EXPECT_EQ(a.reached_exit, b.reached_exit);
  EXPECT_EQ(a.time_s, b.time_s);
  EXPECT_EQ(a.wall_hits, b.wall_hits);
  EXPECT_EQ(a.tilt_change_deg, b.tilt_change_deg);
}

// ------------------------------------------------------------------ Evaluator::report

TEST(EvaluatorReport, GivesSuccessRateMedianTimeAndTheMeans) {
  // The means differ from the medians (3.0 and 0.75 against 2 and 0.5); a timed-out run counts as 120 s (D-R2).
  const EvaluationReport report = Evaluator::report(
      {run_result(true, 20.0, 6, 0.5), run_result(false, 120.0, 2, 1.5), run_result(true, 10.0, 1, 0.25)});
  EXPECT_EQ(report.runs, 3U);
  EXPECT_EQ(report.reached_exit, 2U);
  EXPECT_DOUBLE_EQ(report.success_rate, 2.0 / 3.0);
  EXPECT_DOUBLE_EQ(report.median_time_s, 20.0);
  EXPECT_DOUBLE_EQ(report.mean_wall_hits, 3.0);
  EXPECT_DOUBLE_EQ(report.mean_tilt_change_deg, 0.75);
}

TEST(EvaluatorReport, WithoutRunsIsRefused) { EXPECT_THROW((void)Evaluator::report({}), std::invalid_argument); }

// ------------------------------------------------------------------ Evaluator::run

TEST(Evaluator, PidReachesTheExitWithinTheTimeLimit) {
  const RunResult run = play_one(Evaluator(default_config()), pid(kDefaultGains), {corridor(), 3, {}});
  EXPECT_EQ(run.maze_id, "corridor");
  EXPECT_EQ(run.seed, 3U);
  EXPECT_FALSE(run.target_cell);
  EXPECT_TRUE(run.reached_exit);
  EXPECT_GT(run.time_s, 0.0);
  EXPECT_LT(run.time_s, default_config().time_limit_s);
}

TEST(Evaluator, ARunThatDoesNotReachTheExitCountsAsTheTimeLimit) {
  // Not a whole number of frames, so the last frame ends after the limit.
  const RunResult run = play_one(Evaluator(config_with_limit(1.001)), pid(kNoGains), {corridor(), 3, {}});
  EXPECT_FALSE(run.reached_exit);
  EXPECT_EQ(run.time_s, 1.001);
  EXPECT_EQ(run.tilt_change_deg, 0.0);  // the PID never leaves the level plate
  EXPECT_EQ(run.wall_hits, 0U);  // and the ball never moves
}

TEST(Evaluator, AStrongGainMakesTheBallHitTheWallsManyTimes) {
  EXPECT_GT(play_one(Evaluator(default_config()), pid(kStrong), {corridor(), 1, {}}).wall_hits, 1U);
}

TEST(Evaluator, TheTimeIsTheClockThatEndsTheRunAtTheTimeLimit) {
  // The ball is often hidden and frames are dropped, and all of that time counts. So a limit a little over the time of
  // the run keeps it, and a limit a little under ends it.
  TrainEnvConfig config = default_config();
  config.occlusion_rate_per_s = 2.0;
  config.occlusion_wall_gap_mm = 20.0;
  config.occlusion_min_ms = 250.0;
  config.occlusion_max_ms = 400.0;
  config.frame_drop_chance = 0.3;
  const Scenario scenario{corridor(), 2, {}};
  const RunResult run = play_one(Evaluator(config), pid(kDefaultGains), scenario);
  ASSERT_TRUE(run.reached_exit);
  config.time_limit_s = run.time_s + kLittleOverS;
  const RunResult kept = play_one(Evaluator(config), pid(kDefaultGains), scenario);
  EXPECT_TRUE(kept.reached_exit);
  EXPECT_EQ(kept.time_s, run.time_s);
  config.time_limit_s = run.time_s - kLittleUnderS;
  EXPECT_FALSE(play_one(Evaluator(config), pid(kDefaultGains), scenario).reached_exit);
}

TEST(Evaluator, TheSameScenariosGiveTheSameResultsAndAnotherSeedAnotherResult) {
  const Evaluator evaluator(config_with_limit(5.0));
  const std::vector<Scenario> scenarios = {{demo_maze(), 1, {}}, {corridor(), 2, {}}};
  const std::vector<RunResult> first = evaluator.run(pid(kDefaultGains), scenarios);
  const std::vector<RunResult> second = evaluator.run(pid(kDefaultGains), scenarios);
  ASSERT_EQ(first.size(), scenarios.size());
  for (std::size_t i = 0; i < scenarios.size(); ++i) {
    expect_same(first[i], second.at(i));
  }
  EXPECT_NE(play_one(evaluator, pid(kDefaultGains), {corridor(), 1, {}}).time_s, first[1].time_s);
}

TEST(Evaluator, AScenarioGivesTheSameResultAfterAnotherOne) {
  // The integral of the PID starts from zero in every episode.
  const Evaluator evaluator(config_with_limit(5.0));
  const std::vector<RunResult> both =
      evaluator.run(pid(kStrongIntegral), {{demo_maze(), 1, {}}, {corridor(), 2, {}}});
  expect_same(both.at(1), play_one(evaluator, pid(kStrongIntegral), {corridor(), 2, {}}));
}

TEST(Evaluator, APidWithAnotherMaxTiltThanTheConfigIsRefused) {
  for (const double difference_deg : {-1.0, 1.0}) {
    const PIDController other(kDefaultGains, default_config().max_tilt_deg + difference_deg);
    EXPECT_THROW((void)Evaluator(default_config()).run(other, {{corridor(), 1, {}}}), std::invalid_argument);
  }
}

TEST(Evaluator, AnAiControllerWithoutAModelIsRefused) {
  EXPECT_THROW((void)Evaluator(default_config()).run(AIController(models_dir()), {{corridor(), 1, {}}}), NoModelError);
}

TEST(Evaluator, TheAiPlaysWithThePushForARestingBall) {
  AIController controller(models_dir());
  controller.load("ppo-20261228-2");
  const TrainEnvConfig config = config_with_limit(5.0);
  const EpisodeController alone = episode_controller(controller, config.max_tilt_deg);
  const auto tilt_change_deg = [&](std::uint64_t seed, const EpisodeController& episode_controller) {
    TrainEnv env(config, {});
    const EpisodeStep step = [&env](const std::array<double, 2>& action_deg) { return env.step(action_deg); };
    return play_episode(start_episode(env, demo_maze(), seed), step, episode_controller).tilt_change_deg;
  };
  int pushed_runs = 0;
  for (const std::uint64_t seed : {1U, 9U, 17U, 23U, 27U}) {  // in these runs the ball rests for a moment
    const double with_push = tilt_change_deg(seed, with_resting_ball_push(alone, config.max_tilt_deg));
    EXPECT_EQ(Evaluator(config).run(controller, {{demo_maze(), seed, {}}}).at(0).tilt_change_deg, with_push) << seed;
    pushed_runs += tilt_change_deg(seed, alone) != with_push ? 1 : 0;
  }
  EXPECT_GT(pushed_runs, 0);  // another compiler gives a slightly different ball path
}

TEST(Evaluator, TheObservationIsBuiltWithTheScalesOfTheModel) {
  // The same weights with other scales in the metadata give another run.
  const fs::path folder = fs::temp_directory_path() / ("ondos_evaluator_" + std::to_string(std::random_device{}()));
  fs::create_directories(folder);
  fs::copy_file(weights_file(models_dir(), kModelVersion), weights_file(folder, kModelVersion));
  std::ofstream(metadata_file(folder, kModelVersion))
      << Json{{"model_version", kModelVersion},
              {"policy", "imitation"},
              {"observation_scales", {{"velocity_mm_s", 5.0}, {"tilt_deg", 1.0}, {"target_offset_mm", 1.0}}}};
  AIController saved(models_dir());
  saved.load(kModelVersion);
  AIController rescaled(folder);
  rescaled.load(kModelVersion);
  std::error_code ignored;
  fs::remove_all(folder, ignored);
  const Evaluator evaluator(config_with_limit(2.0));
  const std::vector<Scenario> scenarios = {{demo_maze(), 3, {}}};
  EXPECT_NE(evaluator.run(saved, scenarios).at(0).tilt_change_deg,
            evaluator.run(rescaled, scenarios).at(0).tilt_change_deg);
}

// ------------------------------------------------------------------ targets other than the exit

TEST(EvaluatorTarget, TheRunEndsOnTheTargetCell) {
  // A wall between the second and the third cell: only the target can be reached, not the exit.
  const MazeGrid split = corridor({kSides | kWallWest, kSides | kWallEast, kSides | kWallWest, kSides | kWallEast});
  const Evaluator evaluator(default_config());
  const RunResult run = play_one(evaluator, pid(kDefaultGains), {split, 3, Cell{0, 1}});
  EXPECT_EQ(run.maze_id, "corridor");
  EXPECT_EQ(run.target_cell, (std::optional<Cell>{{0, 1}}));
  EXPECT_TRUE(run.reached_exit);
  // Without a way to it a target is refused, here the exit marker.
  EXPECT_THROW((void)play_one(evaluator, pid(kDefaultGains), {split, 3, {}}), std::invalid_argument);
}

TEST(EvaluatorTarget, ASelectedExitCellIsItsCentreAndNotTheExitMarker) {
  // IF-04, is_on_exit: a selected target is measured from the centre of its cell, also in the exit cell.
  Json fields = corridor().to_json();
  fields["exit_x_mm"] = 42.0;
  const MazeGrid off_centre = MazeGrid::from_json(fields);
  const Evaluator evaluator(default_config());
  const RunResult selected = play_one(evaluator, pid(kDefaultGains), {off_centre, 3, off_centre.exit_cell()});
  expect_same(selected, play_one(evaluator, pid(kDefaultGains), {corridor(), 3, {}}));
  // Without a selected target the PID steers to the marker, so its commands in the exit cell differ.
  EXPECT_NE(selected.tilt_change_deg, play_one(evaluator, pid(kDefaultGains), {off_centre, 3, {}}).tilt_change_deg);
}

TEST(EvaluatorTarget, TheStartCellAndCellsOutsideTheMazeAreRefused) {
  for (const Cell target : {Cell{0, 0}, Cell{-1, 1}, Cell{1, 1}, Cell{0, -1}, Cell{0, 4}}) {
    EXPECT_THROW((void)play_one(Evaluator(default_config()), pid(kDefaultGains), {corridor(), 3, target}),
                 std::invalid_argument)
        << target.row << ", " << target.col;
  }
}

// ------------------------------------------------------------------ play_episode on a scripted TrainEnv

const std::vector<BoardPoint> kRoute = {{25.0, 0.0}, {25.0, 25.0}};
const std::vector<BoardPoint> kNoRoute;

TrainResetResult scripted_reset(std::vector<BoardPoint> target_points_mm = kRoute) {
  TrainObservation state;
  state.x_mm = 1.0;
  state.y_mm = 2.0;
  state.vx_mm_s = 3.0;
  state.vy_mm_s = 4.0;
  state.tilt_x_deg = 0.5;
  state.tilt_y_deg = -0.5;
  return {state, {corridor(), Json::object(), std::move(target_points_mm)}};
}

// The steps of an episode in turn, and the actions they were given.
class ScriptedSteps {
 public:
  // A step that lasts `frames` frame periods.
  ScriptedSteps& add(const std::vector<BoardPoint>& target_points_mm, std::size_t wall_hits = 0, int frames = 1) {
    TrainStepResult step;
    step.observation.x_mm = static_cast<double>(steps_.size());
    step.info.frame_dt_s = frames * kFramePeriodS;
    time_s_ += step.info.frame_dt_s;
    step.info.time_s = time_s_;
    step.info.wall_hits.resize(wall_hits);
    step.info.target_points_mm = target_points_mm;
    steps_.push_back(step);
    return *this;
  }
  ScriptedSteps& ends(bool terminated) {
    steps_.back().terminated = terminated;
    steps_.back().truncated = !terminated;
    return *this;
  }

  EpisodeStep step() {
    return [this](const std::array<double, 2>& action_deg) {
      actions_deg.push_back(action_deg);
      return steps_.at(actions_deg.size() - 1);
    };
  }

  std::vector<std::array<double, 2>> actions_deg;

 private:
  std::vector<TrainStepResult> steps_;
  double time_s_ = 0.0;
};

// Gives (4, 2) and (-4, 0) deg in turn and keeps its inputs. From the level plate the first command changes
// (4 + 2) / 2 = 3 deg on average over the axes; from one to the other it is (8 + 2) / 2 = 5 deg.
class ScriptedController {
 public:
  EpisodeController controller() {
    return [this](const ControllerInput& input) {
      inputs.push_back(input);
      return inputs.size() % 2 == 1 ? TargetTiltDeg{4.0, 2.0} : TargetTiltDeg{-4.0, 0.0};
    };
  }

  std::vector<ControllerInput> inputs;
};

TEST(PlayEpisode, TheControllerGetsTheStateTheRouteAndItsPreviousCommand) {
  ScriptedSteps steps;
  steps.add({{50.0, 0.0}}, 0, 2).add(kRoute).ends(true);
  ScriptedController controller;
  play_episode(scripted_reset(), steps.step(), controller.controller());
  ASSERT_EQ(controller.inputs.size(), 2U);
  const ControllerInput& first = controller.inputs[0];
  EXPECT_EQ(first.ball.x_mm, 1.0);
  EXPECT_EQ(first.ball.y_mm, 2.0);
  EXPECT_EQ(first.ball.vx_mm_s, 3.0);
  EXPECT_EQ(first.ball.vy_mm_s, 4.0);
  EXPECT_EQ(first.platform.tilt_x_deg, 0.5);
  EXPECT_EQ(first.platform.tilt_y_deg, -0.5);
  EXPECT_EQ(first.target_points_mm.size(), kRoute.size());
  EXPECT_EQ(first.previous_command.target_tilt_x_deg, 0.0);
  EXPECT_EQ(first.previous_command.target_tilt_y_deg, 0.0);
  EXPECT_FALSE(first.dt_s);
  const ControllerInput& second = controller.inputs[1];
  EXPECT_EQ(second.ball.x_mm, 0.0);
  ASSERT_EQ(second.target_points_mm.size(), 1U);
  EXPECT_EQ(second.target_points_mm[0].x_mm, 50.0);
  EXPECT_EQ(second.previous_command.target_tilt_x_deg, 4.0);
  EXPECT_EQ(second.previous_command.target_tilt_y_deg, 2.0);
  EXPECT_EQ(second.dt_s, std::optional<double>(2 * kFramePeriodS));  // a dropped frame is in it, as at runtime
}

TEST(PlayEpisode, WithoutARouteThePlateIsLevelledAndTheControllerStartsAgain) {
  ScriptedSteps steps;
  steps.add(kNoRoute).add(kNoRoute).add(kRoute).add(kRoute).ends(true);
  ScriptedController controller;
  play_episode(scripted_reset(), steps.step(), controller.controller());
  const std::vector<std::array<double, 2>> expected = {{4.0, 2.0}, {0.0, 0.0}, {0.0, 0.0}, {-4.0, 0.0}};
  EXPECT_EQ(steps.actions_deg, expected);
  ASSERT_EQ(controller.inputs.size(), 2U);
  EXPECT_EQ(controller.inputs[1].ball.x_mm, 2.0);  // the first state with a route again
  EXPECT_EQ(controller.inputs[1].previous_command.target_tilt_x_deg, 0.0);
  EXPECT_FALSE(controller.inputs[1].dt_s);
}

TEST(PlayEpisode, ThePushGrowsWhileTheBallRestsAndStartsAgainWithTheController) {
  constexpr int kRestingSteps = 100;  // the ball of ScriptedSteps has no speed
  ScriptedSteps steps;
  for (int i = 0; i < kRestingSteps; ++i) {
    steps.add(kRoute);
  }
  steps.add(kNoRoute).add(kRoute).add(kRoute).ends(true);
  const EpisodeController gentle = [](const ControllerInput&) { return TargetTiltDeg{2.0, 1.0}; };
  play_episode(scripted_reset(), steps.step(), with_resting_ball_push(gentle, 4.0));
  ASSERT_EQ(steps.actions_deg.size(), kRestingSteps + 3U);
  EXPECT_EQ(steps.actions_deg.front(), (std::array<double, 2>{2.0, 1.0}));
  EXPECT_EQ(steps.actions_deg.at(kRestingSteps), (std::array<double, 2>{4.0, 2.0}));
  EXPECT_EQ(steps.actions_deg.at(kRestingSteps + 1), (std::array<double, 2>{0.0, 0.0}));  // no route: level
  EXPECT_EQ(steps.actions_deg.back(), (std::array<double, 2>{2.0, 1.0}));
}

TEST(PlayEpisode, SumsUpTheWholeEpisode) {
  // Four commands: two in a row, one before frames without a route, and one after them, from the level plate again.
  ScriptedSteps steps;
  steps.add(kRoute, 2).add(kRoute, 0, 2).add(kNoRoute, 1).add(kNoRoute, 3).add(kRoute, 1).add(kRoute).ends(true);
  ScriptedController controller;
  const EpisodeSummary summary = play_episode(scripted_reset(), steps.step(), controller.controller());
  EXPECT_TRUE(summary.reached_exit);
  EXPECT_EQ(summary.wall_hits, 7U);
  EXPECT_DOUBLE_EQ(summary.time_s, 7 * kFramePeriodS);
  // 3 from the level plate, 5, 5, and (4 + 0) / 2 = 2 from the level plate for (-4, 0).
  EXPECT_DOUBLE_EQ(summary.tilt_change_deg, (3.0 + 5.0 + 5.0 + 2.0) / 4.0);
}

TEST(PlayEpisode, AnEpisodeCanEndWhileTheBallIsNotVisible) {
  for (const bool terminated : {true, false}) {
    ScriptedSteps steps;
    steps.add(kNoRoute).add(kNoRoute, 1).ends(terminated);
    ScriptedController controller;
    const EpisodeSummary summary = play_episode(scripted_reset(), steps.step(), controller.controller());
    EXPECT_EQ(summary.reached_exit, terminated);
    EXPECT_EQ(summary.wall_hits, 1U);
    EXPECT_EQ(controller.inputs.size(), 1U);
    EXPECT_EQ(steps.actions_deg.size(), 2U);
  }
}

TEST(PlayEpisode, AResetWithoutARouteIsRefused) {
  ScriptedSteps steps;
  ScriptedController controller;
  EXPECT_THROW(play_episode(scripted_reset(kNoRoute), steps.step(), controller.controller()), std::invalid_argument);
  EXPECT_TRUE(controller.inputs.empty());
}

}  // namespace
}  // namespace ondos::auto_controller
