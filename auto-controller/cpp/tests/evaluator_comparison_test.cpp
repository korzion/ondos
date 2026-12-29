// Comparison test (CONTRIBUTING, C++ port): the C++ Evaluator gets the same inputs as the Python one did and must give
// the same outputs (tests/golden/evaluator/README.md).
#include <gtest/gtest.h>

#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/episode_player.h"
#include "ondos/auto_controller/evaluator.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "pid_test_inputs.h"

namespace ondos::auto_controller {
namespace {

// Counts given in tests/golden/evaluator/README.md: a golden file with fewer cases must not pass.
constexpr std::size_t kGoldenScriptedCount = 9;
constexpr std::size_t kGoldenReportCount = 3;
constexpr double kPidToleranceDeg = 1e-12;
constexpr double kAiToleranceDeg = 1e-5;  // PyTorch computes the network in float32
constexpr double kTolerance = 1e-9;

const Json& golden() {
  static const Json kGolden = [] {
    std::ifstream file(std::string(ONDOS_EVALUATOR_GOLDEN_DIR) + "/python_evaluator_golden.json");
    return Json::parse(file);
  }();
  return kGolden;
}

// The config of the golden data: the tilt limit and the latency of the file were changed later (#442).
TrainEnvConfig default_config() {
  TrainEnvConfig config = load_train_env_config(std::filesystem::path(ONDOS_REPO_DIR) / "auto-controller" / "ai" /
                                                "config" / "train_env.json");
  config.max_tilt_deg = 4.0;
  config.latency_ms = {100.0, 70.0, 130.0};
  return config;
}

// [x_mm, y_mm, vx_mm_s, vy_mm_s, tilt_x_deg, tilt_y_deg]
TrainObservation observation_from(const Json& state) {
  TrainObservation observation;
  observation.x_mm = state.at(0).get<double>();
  observation.y_mm = state.at(1).get<double>();
  observation.vx_mm_s = state.at(2).get<double>();
  observation.vy_mm_s = state.at(3).get<double>();
  observation.tilt_x_deg = state.at(4).get<double>();
  observation.tilt_y_deg = state.at(5).get<double>();
  return observation;
}

TEST(EvaluatorComparison, SameCommandsAndTotalsAsPythonOnScriptedEpisodes) {
  const double max_tilt_deg = default_config().max_tilt_deg;
  const double frame_dt_s = golden().at("step_dt_s").get<double>();
  const MazeGrid maze = MazeGrid::load(std::filesystem::path(ONDOS_REPO_DIR) / "shared" / "mazes" / "demo.json");
  const Json& cases = golden().at("scripted");
  ASSERT_EQ(cases.size(), kGoldenScriptedCount);
  for (const Json& item : cases) {
    const auto name = item.at("controller").get<std::string>();
    SCOPED_TRACE(name + ", " + std::to_string(item.at("steps").size()) + " steps");
    const bool is_pid = name == "pid";
    AIController ai(std::filesystem::path(ONDOS_REPO_DIR) / "auto-controller" / "ai" / "models");
    if (!is_pid) {
      ai.load(name);
    }
    const EpisodeController controller =
        is_pid ? episode_controller(PIDController(gains_from(golden().at("pid_settings")), max_tilt_deg))
               : episode_controller(ai, max_tilt_deg);
    const double tolerance_deg = is_pid ? kPidToleranceDeg : kAiToleranceDeg;

    const Json& steps = item.at("steps");
    const Json& expected_actions = item.at("actions_deg");
    std::size_t step_count = 0;
    const EpisodeStep step = [&](const std::array<double, 2>& action_deg) {
      EXPECT_NEAR(action_deg[0], expected_actions.at(step_count).at(0).get<double>(), tolerance_deg) << step_count;
      EXPECT_NEAR(action_deg[1], expected_actions.at(step_count).at(1).get<double>(), tolerance_deg) << step_count;
      const Json& row = steps.at(step_count);
      ++step_count;
      TrainStepResult result;
      result.observation = observation_from(row.at("state"));
      result.terminated = row.at("terminated").get<bool>();
      result.truncated = row.at("truncated").get<bool>();
      result.info.frame_dt_s = frame_dt_s;
      result.info.time_s = static_cast<double>(step_count) * frame_dt_s;
      result.info.wall_hits.resize(row.at("wall_hits").get<std::size_t>());
      result.info.target_points_mm = points_from(row.at("target_points_mm"));
      return result;
    };
    const Json& reset = item.at("reset");
    const EpisodeSummary summary = play_episode(
        {observation_from(reset.at("state")), {maze, Json::object(), points_from(reset.at("target_points_mm"))}}, step,
        controller);

    const Json& expected = item.at("result");
    EXPECT_EQ(step_count, steps.size());
    EXPECT_EQ(summary.reached_exit, expected.at("reached_exit").get<bool>());
    EXPECT_EQ(summary.wall_hits, expected.at("wall_hits").get<std::size_t>());
    EXPECT_NEAR(summary.tilt_change_deg, expected.at("tilt_change_deg").get<double>(), tolerance_deg);
    if (summary.reached_exit) {  // Evaluator::run gives the time limit for the others
      EXPECT_NEAR(summary.time_s, expected.at("time_s").get<double>(), kTolerance);
    }
  }
}

TEST(EvaluatorComparison, SameReportAsPython) {
  const Json& cases = golden().at("reports");
  ASSERT_EQ(cases.size(), kGoldenReportCount);
  for (const Json& item : cases) {
    std::vector<RunResult> runs;
    for (const Json& row : item.at("runs")) {
      RunResult run;
      run.reached_exit = row.at("reached_exit").get<bool>();
      run.time_s = row.at("time_s").get<double>();
      run.wall_hits = row.at("wall_hits").get<std::size_t>();
      run.tilt_change_deg = row.at("tilt_change_deg").get<double>();
      runs.push_back(run);
    }
    const EvaluationReport report = Evaluator::report(runs);
    const Json& expected = item.at("report");
    EXPECT_EQ(report.runs, expected.at("runs").get<std::size_t>());
    EXPECT_EQ(report.reached_exit, expected.at("reached_exit").get<std::size_t>());
    EXPECT_NEAR(report.success_rate, expected.at("success_rate").get<double>(), kTolerance);
    EXPECT_NEAR(report.median_time_s, expected.at("median_time_s").get<double>(), kTolerance);
    EXPECT_NEAR(report.mean_wall_hits, expected.at("mean_wall_hits").get<double>(), kTolerance);
    EXPECT_NEAR(report.mean_tilt_change_deg, expected.at("mean_tilt_change_deg").get<double>(), kTolerance);
  }
}

#if defined(_MSC_VER)

TEST(EvaluatorComparison, SameRunsAsPythonWithoutRandomValues) {
  GTEST_SKIP() << "vcpkg builds Bullet on MSVC with /fp:fast, so the ball path is compared with PyBullet's on Linux "
                  "only (tests/golden/train_env/README.md, Tolerance)";
}

#else

constexpr std::size_t kGoldenRunCount = 8;

// The config of the golden runs: every random range is its nominal value, no noise, no hidden ball, no dropped frame.
TrainEnvConfig config_without_random_values() {
  TrainEnvConfig config = default_config();
  config.noise_std_mm.nominal = 0.0;
  for (RandomisedParameter* parameter :
       {&config.friction_coeff, &config.restitution, &config.latency_ms, &config.noise_std_mm, &config.tilt_offset_deg,
        &config.step_dt_s, &config.start_offset_cells}) {
    parameter->random_min = parameter->nominal;
    parameter->random_max = parameter->nominal;
  }
  config.occlusion_rate_per_s = 0.0;
  config.frame_drop_chance = 0.0;
  return config;
}

TEST(EvaluatorComparison, SameRunsAsPythonWithoutRandomValues) {
  const Json& cases = golden().at("runs");
  ASSERT_EQ(cases.size(), kGoldenRunCount);
  for (const Json& item : cases) {
    TrainEnvConfig config = config_without_random_values();
    config.time_limit_s = item.at("time_limit_s").get<double>();
    const MazeGrid maze = MazeGrid::from_json(item.at("maze"));
    SCOPED_TRACE(maze.maze_id() + ", " + std::to_string(maze.cols()) + " columns");
    const Json& expected = item.at("result");
    const PIDController pid(gains_from(golden().at("pid_settings")), config.max_tilt_deg);
    const RunResult run =
        Evaluator(config).run(pid, {{maze, expected.at("seed").get<std::uint64_t>(), std::nullopt}}).at(0);
    EXPECT_EQ(run.maze_id, expected.at("maze_id").get<std::string>());
    EXPECT_EQ(run.reached_exit, expected.at("reached_exit").get<bool>());
    EXPECT_EQ(run.wall_hits, expected.at("wall_hits").get<std::size_t>());
    EXPECT_NEAR(run.time_s, expected.at("time_s").get<double>(), kTolerance);
    EXPECT_NEAR(run.tilt_change_deg, expected.at("tilt_change_deg").get<double>(), kTolerance);
  }
}

#endif

}  // namespace
}  // namespace ondos::auto_controller
