// PPOTrainer (D.5): reinforcement learning (PPO), step 2 of Learning.
//
//   train(total_steps)                train in TrainEnv, starting from the weights of a saved model
//   save(models_dir, date, source)    write ppo-<YYYYMMDD>-<n>; returns the model_version
//
// Several copies of TrainEnv run in parallel threads. Every episode has one of the given mazes and random physics
// (IF-08), so the model does not fit one maze or one exact platform.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/observation_scales.h"
#include "ondos/auto_controller/ppo_player.h"
#include "ondos/auto_controller/ppo_updater.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

// STARTING VALUES, to be tuned with the trained models.
struct PpoTrainerSettings {
  std::uint64_t seed = 0;
  std::size_t environment_count = 8;
  std::size_t steps_per_environment = 1024;  // in one rollout
  // In the rollouts that start before this many steps only the value network learns: the start model has none, and its
  // poor first values would spoil the policy.
  std::size_t warmup_steps = 100'000;
  // The start model has no random part of its actions either: it starts at exp(-2.1) = 0.12 of the range -1...1. Noise
  // costs tilt_change_penalty_per_deg2; with too much of it the model learns to keep the plate still (#442).
  float start_log_std = -2.1F;
  PpoSettings ppo;
};

// One point of the learning curve: means over the last 100 episodes that ended.
struct CurvePoint {
  std::size_t steps = 0;
  std::size_t episode_count = 0;  // how many episodes the means are of; 0 until one has ended
  double mean_reward = 0.0;
  double mean_episode_steps = 0.0;
  double exit_rate = 0.0;
};

class PPOTrainer {
 public:
  // Reads the start model from models_dir. Throws ModelLoadError when it cannot be used, std::invalid_argument for no
  // mazes. The same model, mazes, settings and build give the same result, on every number of threads.
  PPOTrainer(std::vector<MazeGrid> mazes, std::string start_model_version, const std::filesystem::path& models_dir,
             const TrainEnvConfig& config, const PpoTrainerSettings& settings = {});
  // Not copied or moved: the players and the updater keep references to the mazes and the network.
  PPOTrainer(const PPOTrainer&) = delete;
  PPOTrainer& operator=(const PPOTrainer&) = delete;
  PPOTrainer(PPOTrainer&&) = delete;
  PPOTrainer& operator=(PPOTrainer&&) = delete;
  ~PPOTrainer() = default;

  // Trains in whole rollouts until total_steps are reached; another call goes on. on_rollout gets a new point of the
  // learning curve after every rollout.
  void train(std::size_t total_steps, const std::function<void(const CurvePoint&)>& on_rollout = {});

  // source says what was trained with, e.g. the mazes and targets; it is saved in the model's JSON. Throws
  // std::logic_error before train().
  std::string save(const std::filesystem::path& models_dir, std::string_view date, const Json& source) const;

  [[nodiscard]] const std::vector<CurvePoint>& curve() const { return curve_; }
  [[nodiscard]] const ActorCritic& network() const { return network_; }

 private:
  [[nodiscard]] PpoRows play_rollout();
  [[nodiscard]] CurvePoint curve_point() const;

  std::vector<MazeGrid> mazes_;
  std::string start_model_version_;
  TrainEnvConfig config_;
  PpoTrainerSettings settings_;
  ObservationScales scales_;
  TrainRandom random_;  // of the first value network and of the order of the rows
  ActorCritic network_;
  std::size_t thread_count_;
  PpoUpdater updater_;
  std::vector<std::unique_ptr<PpoPlayer>> players_;
  std::size_t step_count_ = 0;
  std::deque<FinishedEpisode> last_episodes_;
  std::vector<CurvePoint> curve_;
};

}  // namespace ondos::auto_controller
