// PpoPlayer: one training environment of PPO. It plays the network's actions with a random part added, so that PPO sees
// what other actions lead to, and writes down what the updates need.
#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/episode_stepper.h"
#include "ondos/auto_controller/observation_builder.h"
#include "ondos/auto_controller/ppo_updater.h"
#include "ondos/auto_controller/train_env.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

struct FinishedEpisode {
  double reward = 0.0;
  std::size_t step_count = 0;
  bool reached_exit = false;
};

// The steps of one environment, in the order they were played.
struct Rollout {
  PpoRows rows;
  std::vector<FinishedEpisode> episodes;  // the ones that ended in these steps
};

class PpoPlayer {
 public:
  // Every episode is played on one of the mazes, drawn at random, with random physics. mazes must outlive the player.
  PpoPlayer(const TrainEnvConfig& config, const std::vector<MazeGrid>& mazes, const ObservationBuilder& builder,
            std::uint64_t seed);
  // Not copied or moved: the episode keeps a reference to this player's environment.
  PpoPlayer(const PpoPlayer&) = delete;
  PpoPlayer& operator=(const PpoPlayer&) = delete;
  PpoPlayer(PpoPlayer&&) = delete;
  PpoPlayer& operator=(PpoPlayer&&) = delete;
  ~PpoPlayer() = default;

  // Plays the next step_count steps. An episode goes on in the next call where it was stopped.
  Rollout play(const ActorCritic& network, std::size_t step_count, const PpoSettings& settings);

 private:
  void start_next_episode(std::optional<std::uint64_t> seed);

  const std::vector<MazeGrid>& mazes_;
  ObservationBuilder builder_;
  TrainEnv env_;
  TrainRandom random_;
  std::optional<EpisodeStepper> episode_;
  std::vector<float> network_input_;  // for the next action
  FinishedEpisode running_;  // of the episode that is not finished yet
};

}  // namespace ondos::auto_controller
