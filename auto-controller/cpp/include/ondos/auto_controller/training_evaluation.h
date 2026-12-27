// The evaluation that is saved with a trained model: the exit (D-R1), the comparison with the PID Controller (D-R2) and
// every possible target of the training mazes.
#pragma once

#include <cstddef>
#include <filesystem>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/training_config.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

// Plays all runs of the evaluation on thread_count threads and returns the "evaluation" object of the model's JSON.
[[nodiscard]] Json evaluate_model(const AIController& controller, const TrainingConfig& config,
                                  const TrainEnvConfig& env_config, const std::filesystem::path& repo_dir,
                                  std::size_t thread_count);

}  // namespace ondos::auto_controller
