#include "ondos/auto_controller/evaluator.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

#include "ondos/auto_controller/train_env.h"
#include "ondos/json.h"

namespace ondos::auto_controller {
namespace {

// The maze with its exit in the centre of the target cell. TrainEnv uses the exit only as the target (route, reward,
// end of the episode), so this is the same episode as with a selected target (IF-04, vision/maze target_cell).
MazeGrid with_target(const MazeGrid& maze, std::optional<Cell> target_cell) {
  if (!target_cell) {
    return maze;  // the exit marker, which need not be in the centre of its cell
  }
  const Cell target = *target_cell;
  if (target.row < 0 || target.row >= maze.rows() || target.col < 0 || target.col >= maze.cols() ||
      target == maze.start_cell()) {
    throw std::invalid_argument("target cell (" + std::to_string(target.row) + ", " + std::to_string(target.col) +
                                ") is outside maze " + maze.maze_id() + " or its start cell");
  }
  const BoardPoint centre_mm = maze.cell_centre_mm(target);
  Json fields = maze.to_json();
  fields["exit_cell"] = {{"row", target.row}, {"col", target.col}};
  fields["exit_x_mm"] = centre_mm.x_mm;
  fields["exit_y_mm"] = centre_mm.y_mm;
  return MazeGrid::from_json(fields);
}

double median(std::vector<double> values) {
  std::sort(values.begin(), values.end());
  const std::size_t middle = values.size() / 2;
  return values.size() % 2 == 1 ? values[middle] : (values[middle - 1] + values[middle]) / 2.0;
}

}  // namespace

Evaluator::Evaluator(TrainEnvConfig config) : config_(std::move(config)) {}

std::vector<RunResult> Evaluator::run(const AIController& controller, const std::vector<Scenario>& scenarios) const {
  return play(episode_controller(controller, config_.max_tilt_deg), scenarios);
}

std::vector<RunResult> Evaluator::run(const PIDController& controller, const std::vector<Scenario>& scenarios) const {
  if (controller.max_tilt_deg() != config_.max_tilt_deg) {
    throw std::invalid_argument("the PID max_tilt_deg is " + std::to_string(controller.max_tilt_deg()) +
                                ", the config has " + std::to_string(config_.max_tilt_deg) +
                                ": both controllers must play with the same limits");
  }
  return play(episode_controller(controller), scenarios);
}

std::vector<RunResult> Evaluator::play(const EpisodeController& controller,
                                       const std::vector<Scenario>& scenarios) const {
  TrainEnv env(config_, {});  // every scenario has its maze, so there is no mazes folder
  std::vector<RunResult> runs;
  for (const Scenario& scenario : scenarios) {
    TrainResetOptions options;
    options.maze = with_target(scenario.maze, scenario.target_cell);
    const TrainResetResult reset = env.reset(scenario.seed, options);
    const EpisodeSummary episode = play_episode(
        reset, [&env](const std::array<double, 2>& action_deg) { return env.step(action_deg); }, controller);
    RunResult run;
    run.maze_id = scenario.maze.maze_id();
    run.seed = scenario.seed;
    run.target_cell = scenario.target_cell;
    run.reached_exit = episode.reached_exit;
    run.time_s = episode.reached_exit ? episode.time_s : config_.time_limit_s;
    run.wall_hits = episode.wall_hits;
    run.tilt_change_deg = episode.tilt_change_deg;
    runs.push_back(std::move(run));
  }
  return runs;
}

EvaluationReport Evaluator::report(const std::vector<RunResult>& runs) {
  if (runs.empty()) {
    throw std::invalid_argument("no runs to report");
  }
  EvaluationReport report;
  std::vector<double> times_s;
  for (const RunResult& run : runs) {
    report.reached_exit += run.reached_exit ? 1U : 0U;
    report.mean_wall_hits += static_cast<double>(run.wall_hits);
    report.mean_tilt_change_deg += run.tilt_change_deg;
    times_s.push_back(run.time_s);
  }
  const auto run_count = static_cast<double>(runs.size());
  report.runs = runs.size();
  report.success_rate = static_cast<double>(report.reached_exit) / run_count;
  report.median_time_s = median(std::move(times_s));
  report.mean_wall_hits /= run_count;
  report.mean_tilt_change_deg /= run_count;
  return report;
}

}  // namespace ondos::auto_controller
