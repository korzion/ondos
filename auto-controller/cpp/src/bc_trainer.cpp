#include "ondos/auto_controller/bc_trainer.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>

#include "ondos/auto_controller/episode_player.h"
#include "ondos/auto_controller/model_saving.h"
#include "ondos/auto_controller/parallel.h"
#include "ondos/auto_controller/train_env.h"

namespace ondos::auto_controller {
namespace {

constexpr char kMethod[] = "bc";

float normalized(double tilt_deg, double max_tilt_deg) {
  return static_cast<float>(std::clamp(tilt_deg / max_tilt_deg, -1.0, 1.0));
}

// The rows of one episode; none when the ball did not reach the exit.
DemonstrationRows demonstrate(const TrainEnvConfig& config, const MazeGrid& maze, const PIDController& controller,
                              const ObservationBuilder& builder, std::uint64_t seed) {
  TrainEnv env(config, {});  // the maze is given, so there is no mazes folder
  DemonstrationRows rows;
  const EpisodeController pid = episode_controller(controller);
  const EpisodeSummary episode = play_episode(
      start_episode(env, maze, seed), [&env](const std::array<double, 2>& action_deg) { return env.step(action_deg); },
      [&](const ControllerInput& input) {
        const TargetTiltDeg command = pid(input);
        const std::vector<float> network_input = network_input_of(input, builder);
        rows.inputs.insert(rows.inputs.end(), network_input.begin(), network_input.end());
        rows.actions.push_back(normalized(command.target_tilt_x_deg, config.max_tilt_deg));
        rows.actions.push_back(normalized(command.target_tilt_y_deg, config.max_tilt_deg));
        return command;
      });
  return episode.reached_exit ? rows : DemonstrationRows{};
}

}  // namespace

BCTrainer::BCTrainer(const ObservationScales& scales, std::uint64_t seed, const BcSettings& settings)
    : scales_(scales), seed_(seed), settings_(settings) {}

void BCTrainer::fit(const DemonstrationRows& rows, const Json& source) {
  TrainRandom random(seed_);
  ActorCritic network;
  network.initialize(random);
  const BcResult result = clone_behaviour(network.policy, rows, settings_, random);
  training_ = {{"net_arch", network.net_arch()},
{"method", kMethod},
               {"source", source},
               {"rows", rows.size()},
               {"validation_rows", result.validation_row_count},
               {"validation_loss", result.validation_loss},
               {"epochs", settings_.epochs},
               {"batch_size", settings_.batch_size},
               {"learning_rate", settings_.learning_rate},
               {"seed", seed_}};
  network_ = std::move(network);
}

std::string BCTrainer::save(const std::filesystem::path& models_dir, std::string_view date) const {
  if (!network_) {
    throw std::logic_error("call fit() before save()");
  }
  return save_model(network_->policy, {kMethod, scales_, training_}, date, models_dir);
}

PidDemonstrations collect_pid_demonstrations(const TrainEnvConfig& config, const std::vector<MazeGrid>& mazes,
                                             const PIDController& controller, const ObservationBuilder& builder,
                                             std::size_t episodes, std::uint64_t first_seed,
                                             std::size_t thread_count) {
  if (mazes.empty()) {
    throw std::invalid_argument("the demonstrations need at least one maze");
  }
  std::vector<DemonstrationRows> episode_rows(episodes);
  parallel_for(episodes, thread_count, [&](std::size_t number) {
    episode_rows[number] =
        demonstrate(config, mazes[number % mazes.size()], controller, builder, first_seed + number);
  });
  PidDemonstrations result;
  for (const DemonstrationRows& rows : episode_rows) {
    result.rows.inputs.insert(result.rows.inputs.end(), rows.inputs.begin(), rows.inputs.end());
    result.rows.actions.insert(result.rows.actions.end(), rows.actions.begin(), rows.actions.end());
    result.kept_episodes += rows.size() > 0 ? 1U : 0U;
  }
  return result;
}

}  // namespace ondos::auto_controller
