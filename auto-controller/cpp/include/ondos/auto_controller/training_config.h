// TrainingConfig: what train_models trains with (auto-controller/ai/config/training.json). The environment itself is in
// train_env.json (TrainEnvConfig).
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <vector>

#include "ondos/auto_controller/pid_controller.h"
#include "ondos/cell.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

struct ExtraTarget {
  Cell cell;
  std::size_t copies = 0;  // how often the target is added to the one time it is there already
};

struct TrainingMaze {
  std::filesystem::path file;  // from the repository root
  std::vector<ExtraTarget> extra_targets;
};

struct TrainingConfig {
  std::uint64_t seed = 0;
  std::size_t demonstration_episodes = 0;
  std::size_t ppo_steps = 0;
  std::vector<TrainingMaze> mazes;
  PidGains pid_gains;  // of the demonstrations and of the comparison with the model

  // The evaluation. Its seeds must not be ones the training used, so that the models play cases they have not seen.
  std::uint64_t evaluation_first_seed = 0;
  std::size_t exit_runs = 0;  // D-R1: runs of the model to the exit
  std::size_t comparison_runs = 0;  // D-R2: the first of these cases, which the PID Controller plays too
  std::size_t runs_per_target = 0;  // runs of the model to every possible target
};

// Throws std::invalid_argument for a missing or unknown field, a count of 0, a number that is not a whole number where
// one is needed, more comparison_runs than exit_runs, and evaluation seeds that the training uses; std::runtime_error
// when the file cannot be read.
[[nodiscard]] TrainingConfig load_training_config(const std::filesystem::path& path);
[[nodiscard]] TrainingConfig training_config_from_json(const Json& data);

// The same fields as the file, to be saved with the models.
[[nodiscard]] Json to_json(const TrainingConfig& config);

// One maze for every target of a training maze, so that a random one of the list gives a random target. Throws
// std::invalid_argument for an extra target that is not a possible target of its maze.
[[nodiscard]] std::vector<MazeGrid> mazes_for_training(const TrainingConfig& config,
                                                       const std::filesystem::path& repo_dir);

}  // namespace ondos::auto_controller
