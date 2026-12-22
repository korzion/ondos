// Evaluator (D.5): compares the AI Controller and the PID Controller on fixed scenarios in TrainEnv, including targets
// other than the exit.
//
//   run(controller, scenarios) -> one result per scenario
//   report(runs)               -> success rate, median time, wall hits and tilt smoothness
//
// Both controllers play the same scenarios with the same TrainEnv configuration, limits and time limit, so their
// reports can be compared.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/episode_player.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/cell.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

struct Scenario {
  MazeGrid maze;
  std::uint64_t seed = 0;  // of the episode
  std::optional<Cell> target_cell;  // empty: the exit marker, as in vision/maze
};

struct RunResult {
  std::string maze_id;
  std::uint64_t seed = 0;
  std::optional<Cell> target_cell;
  bool reached_exit = false;  // "exit" means the target, as in vision/ball (IF-04)
  double time_s = 0.0;  // the time limit for a run that does not reach the exit (D-R2)
  std::size_t wall_hits = 0;
  double tilt_change_deg = 0.0;  // mean absolute change between successive commands; lower is smoother
};

struct EvaluationReport {
  std::size_t runs = 0;
  std::size_t reached_exit = 0;
  double success_rate = 0.0;  // 0...1
  double median_time_s = 0.0;
  double mean_wall_hits = 0.0;
  double mean_tilt_change_deg = 0.0;
};

class Evaluator {
 public:
  explicit Evaluator(TrainEnvConfig config);

  // Plays every scenario in order. Throws std::invalid_argument for a maze TrainEnv refuses, for a target that is the
  // start cell, outside the maze or without a way to it, and for a PID Controller with another max_tilt_deg than the
  // configuration (both controllers play with the same limits, D.5); NoModelError without a loaded model.
  [[nodiscard]] std::vector<RunResult> run(const AIController& controller,
                                           const std::vector<Scenario>& scenarios) const;
  [[nodiscard]] std::vector<RunResult> run(const PIDController& controller,
                                           const std::vector<Scenario>& scenarios) const;

  // Throws std::invalid_argument for no runs.
  [[nodiscard]] static EvaluationReport report(const std::vector<RunResult>& runs);

 private:
  [[nodiscard]] std::vector<RunResult> play(const EpisodeController& controller,
                                            const std::vector<Scenario>& scenarios) const;

  TrainEnvConfig config_;
};

}  // namespace ondos::auto_controller
