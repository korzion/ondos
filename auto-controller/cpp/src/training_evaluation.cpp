#include "ondos/auto_controller/training_evaluation.h"

#include <iterator>
#include <optional>
#include <vector>

#include "ondos/auto_controller/evaluator.h"
#include "ondos/auto_controller/maze_target.h"
#include "ondos/auto_controller/parallel.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {
namespace {

Json report_json(const EvaluationReport& report) {
  return {{"runs", report.runs},
          {"reached_exit", report.reached_exit},
          {"success_rate", report.success_rate},
          {"median_time_s", report.median_time_s},
          {"mean_wall_hits", report.mean_wall_hits},
          {"mean_tilt_change_deg", report.mean_tilt_change_deg}};
}

// The runs do not depend on each other, so each is played on its own.
template <typename Controller>
std::vector<RunResult> run_in_parallel(const Evaluator& evaluator, const Controller& controller,
                                       const std::vector<Scenario>& scenarios, std::size_t thread_count) {
  std::vector<RunResult> runs(scenarios.size());
  parallel_for(scenarios.size(), thread_count,
               [&](std::size_t i) { runs[i] = evaluator.run(controller, {scenarios[i]}).front(); });
  return runs;
}

// The runs of one target, or of the exit, follow each other in the list.
EvaluationReport report_of(const std::vector<RunResult>& runs, std::size_t first, std::size_t count) {
  const auto begin = std::next(runs.begin(), static_cast<std::ptrdiff_t>(first));
  return Evaluator::report({begin, std::next(begin, static_cast<std::ptrdiff_t>(count))});
}

}  // namespace

Json evaluate_model(const AIController& controller, const TrainingConfig& config, const TrainEnvConfig& env_config,
                    const std::filesystem::path& repo_dir, std::size_t thread_count) {
  const Evaluator evaluator(env_config);
  const PIDController pid(config.pid_gains, env_config.max_tilt_deg);
  Json mazes = Json::array();
  for (const TrainingMaze& training_maze : config.mazes) {
    const MazeGrid maze = MazeGrid::load(repo_dir / training_maze.file);
    const std::vector<Cell> targets = possible_targets(maze);
    std::vector<Scenario> scenarios;
    for (std::size_t run = 0; run < config.exit_runs; ++run) {
      scenarios.push_back({maze, config.evaluation_first_seed + run, std::nullopt});
    }
    const std::vector<Scenario> comparison(
        scenarios.begin(), std::next(scenarios.begin(), static_cast<std::ptrdiff_t>(config.comparison_runs)));
    for (const Cell& target : targets) {
      for (std::size_t run = 0; run < config.runs_per_target; ++run) {
        scenarios.push_back({maze, config.evaluation_first_seed + run, target});
      }
    }

    const std::vector<RunResult> runs = run_in_parallel(evaluator, controller, scenarios, thread_count);
    const std::vector<RunResult> pid_runs = run_in_parallel(evaluator, pid, comparison, thread_count);
    Json target_reports = Json::array();
    for (std::size_t i = 0; i < targets.size(); ++i) {
      const EvaluationReport report =
          report_of(runs, config.exit_runs + i * config.runs_per_target, config.runs_per_target);
      target_reports.push_back({{"row", targets[i].row},
                                {"col", targets[i].col},
                                {"runs", report.runs},
                                {"reached", report.reached_exit},
                                {"median_time_s", report.median_time_s}});
    }
    mazes.push_back({{"maze_id", maze.maze_id()},
                     {"d_r1", {{"ai", report_json(report_of(runs, 0, config.exit_runs))}}},
                     {"d_r2",
                      {{"ai", report_json(report_of(runs, 0, comparison.size()))},
                       {"pid", report_json(Evaluator::report(pid_runs))}}},
                     {"targets", target_reports}});
  }
  return {{"train_env", to_json(env_config)}, {"first_seed", config.evaluation_first_seed}, {"mazes", mazes}};
}

}  // namespace ondos::auto_controller
