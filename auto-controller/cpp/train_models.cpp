// train_models: trains and evaluates the models of the AI Controller (D.5, Learning), so that every member of the team
// trains them in the same way. It runs offline, never during a game.
//
//   1. the PID Controller plays episodes, and BCTrainer teaches a first model to do the same (bc-<date>-<n>)
//   2. PPOTrainer trains it further by trial and reward (ppo-<date>-<n>)
//   3. both models are evaluated, and the results are saved in their JSON
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <iomanip>
#include <iostream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/bc_trainer.h"
#include "ondos/auto_controller/model_saving.h"
#include "ondos/auto_controller/observation_builder.h"
#include "ondos/auto_controller/parallel.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/ppo_trainer.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/training_config.h"
#include "ondos/auto_controller/training_evaluation.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace {

namespace fs = std::filesystem;
using namespace ondos::auto_controller;
using ondos::Json;
using ondos::MazeGrid;

constexpr int kExitOk = 0;
constexpr int kExitFailure = 1;
constexpr int kExitBadOptions = 2;

struct Options {
  fs::path training_config = fs::path(ONDOS_REPO_DIR) / "auto-controller/ai/config/training.json";
  fs::path train_env_config = fs::path(ONDOS_REPO_DIR) / "auto-controller/ai/config/train_env.json";
  fs::path models_dir = ONDOS_MODELS_DIR;
};

void print_usage(std::ostream& out) {
  const Options defaults;
  out << "Usage: train_models [--training FILE] [--train-env FILE] [--models-dir DIR]\n"
      << "  --training FILE   what to train with (default: " << defaults.training_config.u8string() << ")\n"
      << "  --train-env FILE  the training environment (default: " << defaults.train_env_config.u8string() << ")\n"
      << "  --models-dir DIR  where the models are saved (default: " << defaults.models_dir.u8string() << ")\n";
}

// Empty when an option is unknown or has no value.
std::optional<Options> parse_options(const std::vector<std::string_view>& arguments) {
  Options options;
  for (std::size_t i = 0; i < arguments.size(); i += 2) {
    fs::path* option = arguments[i] == "--training"     ? &options.training_config
                       : arguments[i] == "--train-env"  ? &options.train_env_config
                       : arguments[i] == "--models-dir" ? &options.models_dir
                                                        : nullptr;
    if (option == nullptr || i + 1 == arguments.size()) {
      return std::nullopt;
    }
    *option = fs::path(arguments[i + 1]);  // not u8path: on Windows argv is in the ANSI code page
  }
  return options;
}

// Progress with the seconds since the start.
void log_line(const std::string& text) {
  static const auto kStart = std::chrono::steady_clock::now();
  const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - kStart;
  std::printf("%8.1f s  %s\n", elapsed.count(), text.c_str());
  std::fflush(stdout);
}

std::string fixed(double value, int decimals) {
  std::ostringstream text;
  text << std::fixed << std::setprecision(decimals) << value;
  return text.str();
}

std::string curve_text(const CurvePoint& point) {
  const std::string steps = "PPO " + std::to_string(point.steps) + " steps: ";
  if (point.episode_count == 0) {
    return steps + "no episode has ended yet";
  }
  return steps + "mean reward " + fixed(point.mean_reward, 3) + ", " + fixed(point.mean_episode_steps, 0) +
         " steps per episode, " + fixed(100.0 * point.exit_rate, 0) + "% reached the target";
}

std::string train_bc(const TrainingConfig& config, const TrainEnvConfig& env_config,
                     const std::vector<MazeGrid>& mazes, const Json& source, const Options& options) {
  const ObservationBuilder builder;
  const PidDemonstrations demonstrations =
      collect_pid_demonstrations(env_config, mazes, PIDController(config.pid_gains, env_config.max_tilt_deg), builder,
                                 config.demonstration_episodes, config.seed, available_threads());
  log_line("PID demonstrations: " + std::to_string(demonstrations.kept_episodes) + " of " +
           std::to_string(config.demonstration_episodes) + " episodes kept, " +
           std::to_string(demonstrations.rows.size()) + " rows");
  BCTrainer trainer(builder.scales(), config.seed);
  trainer.fit(demonstrations.rows, {{"kind", "pid_demonstrations"},
                                    {"kept_episodes", demonstrations.kept_episodes},
                                    {"config", source},
                                    {"train_env", to_json(env_config)}});
  std::string version = trainer.save(options.models_dir, date_today());
  log_line("saved " + version);
  return version;
}

std::string train_ppo(const TrainingConfig& config, const TrainEnvConfig& env_config,
                      const std::vector<MazeGrid>& mazes, const std::string& start_model, const Json& source,
                      const Options& options) {
  PpoTrainerSettings settings;
  settings.seed = config.seed;
  PPOTrainer trainer(mazes, start_model, options.models_dir, env_config, settings);
  trainer.train(config.ppo_steps, [](const CurvePoint& point) { log_line(curve_text(point)); });
  std::string version = trainer.save(options.models_dir, date_today(), source);
  log_line("saved " + version);
  return version;
}

void evaluate(const std::string& model_version, const TrainingConfig& config, const TrainEnvConfig& env_config,
              const Options& options) {
  AIController controller(options.models_dir);
  controller.load(model_version);
  const Json evaluation = evaluate_model(controller, config, env_config, ONDOS_REPO_DIR, available_threads());
  save_evaluation(options.models_dir, model_version, evaluation);
  for (const Json& maze : evaluation.at("mazes")) {
    std::size_t runs = 0;
    std::size_t reached = 0;
    for (const Json& target : maze.at("targets")) {
      runs += target.at("runs").get<std::size_t>();
      reached += target.at("reached").get<std::size_t>();
    }
    const std::string name = model_version + " on " + maze.at("maze_id").get<std::string>();
    log_line(name + ", exit (D-R1): " + maze.at("d_r1").at("ai").dump());
    log_line(name + ", D-R2 AI:  " + maze.at("d_r2").at("ai").dump());
    log_line(name + ", D-R2 PID: " + maze.at("d_r2").at("pid").dump());
    log_line(name + ", all targets: " + std::to_string(reached) + " of " + std::to_string(runs) + " runs");
  }
}

void train_models(const Options& options) {
  const TrainingConfig config = load_training_config(options.training_config);
  const TrainEnvConfig env_config = load_train_env_config(options.train_env_config);
  const std::vector<MazeGrid> mazes = mazes_for_training(config, ONDOS_REPO_DIR);
  const Json source = to_json(config);
  log_line(std::to_string(mazes.size()) + " targets, " + std::to_string(available_threads()) + " threads");

  const std::string bc_version = train_bc(config, env_config, mazes, source, options);
  const std::string ppo_version = train_ppo(config, env_config, mazes, bc_version, source, options);
  evaluate(bc_version, config, env_config, options);
  evaluate(ppo_version, config, env_config, options);
}

}  // namespace

int main(int argc, char** argv) {
  try {
    const std::vector<std::string_view> arguments(argv + 1, argv + argc);
    if (arguments.size() == 1 && arguments.front() == "--help") {
      print_usage(std::cout);
      return kExitOk;
    }
    const std::optional<Options> options = parse_options(arguments);
    if (!options) {
      print_usage(std::cerr);
      return kExitBadOptions;
    }
    train_models(*options);
  } catch (const std::exception& error) {
    std::cerr << "train_models: " << error.what() << "\n";
    return kExitFailure;
  }
  return kExitOk;
}
