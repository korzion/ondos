// BCTrainer (D.5): imitation (behaviour cloning), step 1 of Learning.
//
//   fit(rows, source)                 train the model on rows
//   save(models_dir, date)            write bc-<YYYYMMDD>-<n>; returns the model_version
//
// and collect_pid_demonstrations, which makes the rows: the PID Controller plays episodes in TrainEnv, and each of its
// commands is one row (D.5 table: "label: the PID command").
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/behaviour_cloning.h"
#include "ondos/auto_controller/observation_builder.h"
#include "ondos/auto_controller/observation_scales.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

class BCTrainer {
 public:
  // scales: the ones the observations of the rows are built with; saved with the model. The same seed and rows give the
  // same model.
  explicit BCTrainer(const ObservationScales& scales, std::uint64_t seed = 0, const BcSettings& settings = {});

  // Trains a new model. source says where the rows come from; it is saved in the model's JSON. Throws
  // std::invalid_argument for fewer than two rows.
  void fit(const DemonstrationRows& rows, const Json& source);

  // Throws std::logic_error before fit().
  std::string save(const std::filesystem::path& models_dir, std::string_view date) const;

 private:
  ObservationScales scales_;
  std::uint64_t seed_;
  BcSettings settings_;
  std::optional<ActorCritic> network_;
  Json training_;
};

struct PidDemonstrations {
  DemonstrationRows rows;
  std::size_t kept_episodes = 0;
};

// Lets the PID Controller play the mazes in turn, with the seeds first_seed, first_seed + 1, ... Only episodes that
// reach the exit are kept, so the model does not learn from a ball that the PID Controller could not bring there.
[[nodiscard]] PidDemonstrations collect_pid_demonstrations(const TrainEnvConfig& config,
                                                           const std::vector<MazeGrid>& mazes,
                                                           const PIDController& controller,
                                                           const ObservationBuilder& builder, std::size_t episodes,
                                                           std::uint64_t first_seed, std::size_t thread_count);

}  // namespace ondos::auto_controller
