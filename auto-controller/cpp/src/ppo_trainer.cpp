#include "ondos/auto_controller/ppo_trainer.h"

#include <stdexcept>
#include <utility>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/model_saving.h"
#include "ondos/auto_controller/parallel.h"

namespace ondos::auto_controller {
namespace {

constexpr char kMethod[] = "ppo";
constexpr std::size_t kCurveEpisodes = 100;
constexpr std::uint64_t kUpdateSeedOffset = 2'000'000;  // other random numbers than the environments have

ObservationScales scales_of(const std::filesystem::path& models_dir, const std::string& model_version) {
  AIController controller(models_dir);
  controller.load(model_version);
  return controller.observation_builder().scales();
}

// The policy of the start model with a new value network.
ActorCritic start_network(const std::filesystem::path& models_dir, const std::string& model_version, float log_std,
                          TrainRandom& random) {
  ActorCritic network;
  network.initialize(random);
  network.policy = load_policy_network(models_dir, model_version);
  network.log_std.fill(log_std);
  return network;
}

Json curve_json(const std::vector<CurvePoint>& curve) {
  Json points = Json::array();
  for (const CurvePoint& point : curve) {
    const bool has_episodes = point.episode_count > 0;
    points.push_back({{"steps", point.steps},
                      {"mean_reward", has_episodes ? Json(point.mean_reward) : Json()},
                      {"mean_episode_steps", has_episodes ? Json(point.mean_episode_steps) : Json()},
                      {"exit_rate", has_episodes ? Json(point.exit_rate) : Json()}});
  }
  return points;
}

}  // namespace

PPOTrainer::PPOTrainer(std::vector<MazeGrid> mazes, std::string start_model_version,
                       const std::filesystem::path& models_dir, const TrainEnvConfig& config,
                       const PpoTrainerSettings& settings)
    : mazes_(std::move(mazes)),
      start_model_version_(std::move(start_model_version)),
      config_(config),
      settings_(settings),
      scales_(scales_of(models_dir, start_model_version_)),
      random_(settings.seed + kUpdateSeedOffset),
      network_(start_network(models_dir, start_model_version_, settings.start_log_std, random_)),
      thread_count_(available_threads()),
      updater_(network_, settings.ppo, thread_count_) {
  if (mazes_.empty()) {
    throw std::invalid_argument("PPO needs at least one maze");
  }
  for (std::size_t i = 0; i < settings_.environment_count; ++i) {
    players_.push_back(
        std::make_unique<PpoPlayer>(config_, mazes_, ObservationBuilder(scales_), settings_.seed + i));
  }
}

void PPOTrainer::train(std::size_t total_steps, const std::function<void(const CurvePoint&)>& on_rollout) {
  while (step_count_ < total_steps) {
    const bool is_policy_trained = step_count_ >= settings_.warmup_steps;
    const PpoRows rows = play_rollout();
    updater_.train(rows, is_policy_trained, random_);
    curve_.push_back(curve_point());
    if (on_rollout) {
      on_rollout(curve_.back());
    }
  }
}

PpoRows PPOTrainer::play_rollout() {
  std::vector<Rollout> rollouts(players_.size());
  parallel_for(players_.size(), thread_count_, [&](std::size_t i) {
    rollouts[i] = players_[i]->play(network_, settings_.steps_per_environment, settings_.ppo);
  });
  PpoRows rows;
  for (const Rollout& rollout : rollouts) {
    rows.append(rollout.rows);
    last_episodes_.insert(last_episodes_.end(), rollout.episodes.begin(), rollout.episodes.end());
  }
  while (last_episodes_.size() > kCurveEpisodes) {
    last_episodes_.pop_front();
  }
  step_count_ += rows.size();
  return rows;
}

CurvePoint PPOTrainer::curve_point() const {
  CurvePoint point;
  point.steps = step_count_;
  point.episode_count = last_episodes_.size();
  if (last_episodes_.empty()) {
    return point;
  }
  for (const FinishedEpisode& episode : last_episodes_) {
    point.mean_reward += episode.reward;
    point.mean_episode_steps += static_cast<double>(episode.step_count);
    point.exit_rate += episode.reached_exit ? 1.0 : 0.0;
  }
  const auto count = static_cast<double>(last_episodes_.size());
  point.mean_reward /= count;
  point.mean_episode_steps /= count;
  point.exit_rate /= count;
  return point;
}

std::string PPOTrainer::save(const std::filesystem::path& models_dir, std::string_view date,
                             const Json& source) const {
  if (step_count_ == 0) {
    throw std::logic_error("call train() before save()");
  }
  const Json training = {{"method", kMethod},
                         {"start_model_version", start_model_version_},
                         {"source", source},
                         {"train_env", to_json(config_)},
                         {"env_count", settings_.environment_count},
                         {"seed", settings_.seed},
                         {"steps", step_count_},
                         {"warmup_steps", settings_.warmup_steps},
                         {"steps_per_env", settings_.steps_per_environment},
                         {"batch_size", settings_.ppo.batch_size},
                         {"learning_rate", settings_.ppo.learning_rate},
                         {"start_log_std", settings_.start_log_std},
                         {"net_arch", network_.net_arch()},
                         {"curve", curve_json(curve_)}};
  return save_model(network_.policy, {kMethod, scales_, training}, date, models_dir);
}

}  // namespace ondos::auto_controller
