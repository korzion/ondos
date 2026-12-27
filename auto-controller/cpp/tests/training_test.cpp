// Unit tests of Learning (D.5): the parts around the calculations, which training_comparison_test.cpp compares with
// Python.
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <random>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "ondos/auto_controller/actor_critic.h"
#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/bc_trainer.h"
#include "ondos/auto_controller/episode_stepper.h"
#include "ondos/auto_controller/evaluator.h"
#include "ondos/auto_controller/maze_target.h"
#include "ondos/auto_controller/mlp.h"
#include "ondos/auto_controller/model_saving.h"
#include "ondos/auto_controller/parallel.h"
#include "ondos/auto_controller/ppo_player.h"
#include "ondos/auto_controller/ppo_trainer.h"
#include "ondos/auto_controller/ppo_updater.h"
#include "ondos/auto_controller/row_batches.h"
#include "ondos/auto_controller/training_config.h"
#include "ondos/auto_controller/training_evaluation.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {
namespace {

namespace fs = std::filesystem;

constexpr PidGains kGains{0.05, 0.05, 0.02, 2.0};  // of config/training.json
constexpr char kDate[] = "20261224";

fs::path repo_dir() { return fs::path(ONDOS_REPO_DIR); }
fs::path config_dir() { return repo_dir() / "auto-controller" / "ai" / "config"; }
TrainEnvConfig env_config() { return load_train_env_config(config_dir() / "train_env.json"); }
MazeGrid demo_maze() { return MazeGrid::load(repo_dir() / "shared" / "mazes" / "demo.json"); }

// The demo maze with its target next to the start, so that episodes are short.
MazeGrid near_target() { return with_target(demo_maze(), {7, 2}); }

// A folder that is deleted at the end of the test.
class TempFolder {
 public:
  TempFolder() : path_(fs::temp_directory_path() / ("ondos_training_" + std::to_string(std::random_device{}()))) {
    fs::create_directories(path_);
  }
  TempFolder(const TempFolder&) = delete;
  TempFolder& operator=(const TempFolder&) = delete;
  TempFolder(TempFolder&&) = delete;
  TempFolder& operator=(TempFolder&&) = delete;
  ~TempFolder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }

  [[nodiscard]] const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

ActorCritic random_network(std::uint64_t seed) {
  TrainRandom random(seed);
  ActorCritic network;
  network.initialize(random);
  return network;
}

// A network that is not nearly 0, unlike the one initialize() gives.
Mlp random_policy(std::uint64_t seed) {
  TrainRandom random(seed);
  Mlp policy({kNetworkInputCount, 64, 64, kActionCount});
  policy.initialize(random, 1.4, 1.0);
  return policy;
}

std::string save_policy(const Mlp& policy, const fs::path& folder, const std::string& method = "bc") {
  return save_model(policy, {method, ObservationScales{}, Json{{"rows", 3}}}, kDate, folder);
}

Json read_json(const fs::path& path) {
  std::ifstream file(path);
  return Json::parse(file);
}

// ------------------------------------------------------------------ the network

TEST(Mlp, StartsWithOrthogonalWeights) {
  TrainRandom random(1);
  Mlp network({3, 5, 2});
  network.initialize(random, 2.0, 0.5);
  const Mlp::Layer& hidden = network.layers()[0];
  const Mlp::Layer& last = network.layers()[1];
  const auto weight = [&](const Mlp::Layer& layer, std::size_t output, std::size_t input) {
    return static_cast<double>(network.parameters()[layer.weight_index(output, input)]);
  };
  for (std::size_t a = 0; a < 3; ++a) {
    for (std::size_t b = 0; b < 3; ++b) {
      double product = 0.0;
      for (std::size_t output = 0; output < 5; ++output) {
        product += weight(hidden, output, a) * weight(hidden, output, b);
      }
      EXPECT_NEAR(product, a == b ? 4.0 : 0.0, 1e-5);
    }
  }
  double length = 0.0;
  for (std::size_t input = 0; input < 5; ++input) {
    length += weight(last, 0, input) * weight(last, 0, input);
  }
  EXPECT_NEAR(length, 0.25, 1e-5);
}

TEST(Mlp, RefusesAnEmptyLayer) {
  EXPECT_THROW(Mlp({3}), std::invalid_argument);
  EXPECT_THROW(Mlp({3, 0, 2}), std::invalid_argument);
}

TEST(ParallelFor, DoesEveryPieceOnce) {
  std::vector<std::atomic<int>> calls(100);
  parallel_for(calls.size(), 4, [&](std::size_t i) { ++calls[i]; });
  EXPECT_TRUE(std::all_of(calls.begin(), calls.end(), [](const std::atomic<int>& count) { return count == 1; }));
}

TEST(ParallelFor, ThrowsTheExceptionOfAPiece) {
  const auto work = [](std::size_t i) {
    if (i == 7) {
      throw std::runtime_error("piece 7");
    }
  };
  EXPECT_THROW(parallel_for(20, 4, work), std::runtime_error);
  EXPECT_THROW(parallel_for(20, 1, work), std::runtime_error);
}

TEST(ShuffledBatches, HaveEveryRowOnceInANewOrder) {
  TrainRandom random(3);
  std::vector<std::vector<std::size_t>> orders;
  for (int epoch = 0; epoch < 2; ++epoch) {
    const auto batches = shuffled_batches(10, 4, random);
    ASSERT_EQ(batches.size(), 3U);
    EXPECT_EQ(batches.back().size(), 2U);
    std::vector<std::size_t> rows;
    for (const auto& batch : batches) {
      rows.insert(rows.end(), batch.begin(), batch.end());
    }
    orders.push_back(rows);
    std::sort(rows.begin(), rows.end());
    std::vector<std::size_t> expected(10);
    std::iota(expected.begin(), expected.end(), std::size_t{0});
    EXPECT_EQ(rows, expected);
  }
  EXPECT_NE(orders[0], orders[1]);
  EXPECT_THROW((void)shuffled_batches(10, 0, random), std::invalid_argument);
}

// ------------------------------------------------------------------ episodes

constexpr BoardPoint kPoint{10.0, 20.0};

TrainResetResult scripted_reset(const std::vector<BoardPoint>& route) {
  return {TrainObservation{}, TrainResetInfo{demo_maze(), Json::object(), route}};
}

TrainStepResult scripted_step(double x_mm, double reward, const std::vector<BoardPoint>& route) {
  TrainStepResult result;
  result.observation.x_mm = x_mm;
  result.reward = reward;
  result.info.frame_dt_s = 0.02;
  result.info.target_points_mm = route;
  return result;
}

TEST(EpisodeStepper, LevelsThePlateUntilThereIsARouteAgain) {
  const std::vector<TrainStepResult> script = {scripted_step(1.0, 0.5, {kPoint}), scripted_step(2.0, 0.25, {}),
                                               scripted_step(3.0, 0.125, {}), scripted_step(4.0, 1.0, {kPoint})};
  std::vector<std::array<double, 2>> actions;
  EpisodeStepper episode(scripted_reset({kPoint}), [&](const std::array<double, 2>& action) {
    actions.push_back(action);
    return script[actions.size() - 1];
  });
  EXPECT_FALSE(episode.input().dt_s.has_value());

  EXPECT_EQ(episode.apply({1.0, 2.0}).reward, 0.5);
  EXPECT_EQ(episode.input().previous_command.target_tilt_x_deg, 1.0);
  EXPECT_EQ(episode.input().dt_s, 0.02);

  EXPECT_EQ(episode.apply({3.0, 4.0}).reward, 0.25 + 0.125 + 1.0);
  const std::vector<std::array<double, 2>> expected = {{1.0, 2.0}, {3.0, 4.0}, {0.0, 0.0}, {0.0, 0.0}};
  EXPECT_EQ(actions, expected);
  EXPECT_EQ(episode.input().ball.x_mm, 4.0);
  EXPECT_EQ(episode.input().previous_command.target_tilt_x_deg, 0.0);
  EXPECT_FALSE(episode.input().dt_s.has_value());
}

TEST(EpisodeStepper, KeepsTheLastInputWhenTheEpisodeEndsWithoutARoute) {
  TrainStepResult last = scripted_step(9.0, 0.0, {});
  last.truncated = true;
  EpisodeStepper episode(scripted_reset({kPoint}), [&](const std::array<double, 2>&) { return last; });
  const CommandResult result = episode.apply({});
  EXPECT_TRUE(result.is_out_of_time);
  EXPECT_FALSE(result.reached_exit);
  EXPECT_EQ(episode.input().ball.x_mm, 0.0);
  EXPECT_EQ(episode.input().target_points_mm.size(), 1U);
}

TEST(StartEpisode, StartsAgainWhenTheFirstFrameHasNoRoute) {
  TrainEnvConfig config = env_config();
  config.noise_std_mm = {12.0, 12.0, 12.0};  // so much that the ball is often seen outside the grid
  TrainEnv env(config, {});
  TrainResetOptions options;
  options.maze = demo_maze();
  int resets_without_route = 0;
  for (std::uint64_t seed = 0; seed < 30; ++seed) {
    resets_without_route += env.reset(seed, options).info.target_points_mm.empty() ? 1 : 0;
    EXPECT_FALSE(start_episode(env, demo_maze(), seed).info.target_points_mm.empty());
  }
  EXPECT_GT(resets_without_route, 0);
}

TEST(StartEpisode, RefusesAMazeWithoutAWayToTheTarget) {
  Json fields = demo_maze().to_json();
  fields["walls"][0][0] = kWallNorth | kWallEast | kWallSouth | kWallWest;
  fields["walls"][0][1] = fields["walls"][0][1].get<int>() | kWallWest;
  fields["walls"][1][0] = fields["walls"][1][0].get<int>() | kWallSouth;
  TrainEnv env(env_config(), {});
  EXPECT_THROW((void)start_episode(env, with_target(MazeGrid::from_json(fields), {0, 0}), 1), std::invalid_argument);
}

TEST(PossibleTargets, AreAllCellsButTheStart) {
  const MazeGrid maze = demo_maze();
  const std::vector<Cell> targets = possible_targets(maze);
  EXPECT_EQ(targets.size(), 63U);
  EXPECT_EQ(std::count(targets.begin(), targets.end(), *maze.start_cell()), 0);
}

// ------------------------------------------------------------------ saved models

TEST(ModelSaving, TheAiControllerPlaysTheSavedNetwork) {
  const TempFolder folder;
  const Mlp policy = random_policy(5);
  const std::string version = save_policy(policy, folder.path());
  EXPECT_EQ(version, "bc-20261224-1");
  AIController controller(folder.path());
  controller.load(version);

  Observation observation;
  observation.vx_mm_s = 0.3F;
  observation.tilt_y_deg = -0.2F;
  observation.target_tilt_x_deg = 0.1F;
  observation.target_points_mm = {{{0.25F, 0.0F}, {0.5F, -0.1F}, {0.5F, 0.2F}}};
  Mlp::Pass pass;
  policy.forward(network_input(observation, model_input_keys()).data(), 1, pass);
  const NormalizedAction action = controller.act(observation);
  EXPECT_NEAR(action.x, std::clamp(static_cast<double>(pass.outputs()[0]), -1.0, 1.0), 1e-6);
  EXPECT_NEAR(action.y, std::clamp(static_cast<double>(pass.outputs()[1]), -1.0, 1.0), 1e-6);
}

TEST(ModelSaving, ALoadedNetworkIsTheSavedOne) {
  const TempFolder folder;
  const Mlp policy = random_policy(6);
  const Mlp loaded = load_policy_network(folder.path(), save_policy(policy, folder.path()));
  EXPECT_EQ(loaded.parameters(), policy.parameters());
}

TEST(ModelSaving, TheRepositoryModelsCanBeTrainedFurther) {
  const fs::path models = repo_dir() / "auto-controller" / "ai" / "models";
  EXPECT_EQ(load_policy_network(models, "ppo-20261201-2").layers().size(), 3U);
}

TEST(ModelSaving, TheNumberCountsOverBothMethodsAndLoneFiles) {
  const TempFolder folder;
  EXPECT_EQ(next_model_version("ppo", kDate, folder.path() / "missing"), "ppo-20261224-1");
  std::ofstream(folder.path() / "bc-20261224-9.zip") << "x";
  std::ofstream(folder.path() / "bc-20261223-40.json") << "x";
  std::ofstream(folder.path() / "notes.txt") << "x";
  EXPECT_EQ(next_model_version("ppo", kDate, folder.path()), "ppo-20261224-10");
  EXPECT_THROW((void)next_model_version("dqn", kDate, folder.path()), std::invalid_argument);
}

TEST(ModelSaving, TheEvaluationIsAddedToTheMetadata) {
  const TempFolder folder;
  const std::string version = save_policy(random_policy(7), folder.path(), "ppo");
  save_evaluation(folder.path(), version, Json{{"runs", 4}});
  const Json metadata = read_json(metadata_file(folder.path(), version));
  EXPECT_EQ(metadata.at("evaluation"), Json({{"runs", 4}}));
  EXPECT_EQ(metadata.at("policy"), "rl");
  EXPECT_EQ(metadata.at("training"), Json({{"rows", 3}}));
  EXPECT_NO_THROW(AIController(folder.path()).load(version));
}

// ------------------------------------------------------------------ the settings

TEST(TrainingConfig, TheFileOfTheRepositoryCanBeUsed) {
  const TrainingConfig config = load_training_config(config_dir() / "training.json");
  EXPECT_EQ(to_json(training_config_from_json(to_json(config))), to_json(config));
  EXPECT_GE(mazes_for_training(config, repo_dir()).size(), 63U);
}

TEST(TrainingConfig, ExtraTargetsComeUpMoreOften) {
  Json data = to_json(load_training_config(config_dir() / "training.json"));
  data["mazes"] = {{{"file", "shared/mazes/demo.json"}, {"extra_targets", {{{"row", 7}, {"col", 3}, {"copies", 4}}}}}};
  const std::vector<MazeGrid> mazes = mazes_for_training(training_config_from_json(data), repo_dir());
  EXPECT_EQ(mazes.size(), 67U);
  EXPECT_EQ(std::count_if(mazes.begin(), mazes.end(),
                          [](const MazeGrid& maze) { return maze.exit_cell() == Cell{7, 3}; }),
            5);
}

TEST(TrainingConfig, RefusesMistakes) {
  const Json good = to_json(load_training_config(config_dir() / "training.json"));
  const auto refuses = [&](const std::string& pointer, const Json& value) {
    Json data = good;
    data[Json::json_pointer(pointer)] = value;
    EXPECT_THROW((void)training_config_from_json(data), std::invalid_argument) << pointer;
  };
  EXPECT_NO_THROW((void)training_config_from_json(good));
  refuses("/typo", 1);
  refuses("/ppo_steps", 0);
  refuses("/ppo_steps", 1.5);
  refuses("/seed", -1);
  refuses("/mazes", Json::array());
  refuses("/mazes/0/copies", 1);
  refuses("/pid_settings/pid_kp_deg_per_mm", "0.05");
  refuses("/evaluation/first_seed", good.at("demonstration_episodes").get<int>() - 1);
  Json few_demonstrations = good;
  few_demonstrations["demonstration_episodes"] = 1;
  few_demonstrations["evaluation"]["first_seed"] = 7;  // the last environment of PPO has it
  EXPECT_THROW((void)training_config_from_json(few_demonstrations), std::invalid_argument);
  refuses("/evaluation/comparison_runs", good.at("evaluation").at("exit_runs").get<int>() + 1);
}

// ------------------------------------------------------------------ step 1

PidDemonstrations demonstrations(const TrainEnvConfig& config, std::size_t thread_count) {
  return collect_pid_demonstrations(config, {near_target(), with_target(demo_maze(), {7, 1})},
                                    PIDController(kGains, config.max_tilt_deg), ObservationBuilder(), 4, 0,
                                    thread_count);
}

TEST(PidDemonstrationRows, AreTheSameOnEveryNumberOfThreads) {
  const PidDemonstrations one = demonstrations(env_config(), 1);
  const PidDemonstrations four = demonstrations(env_config(), 4);
  EXPECT_EQ(one.kept_episodes, 4U);
  EXPECT_GT(one.rows.size(), 100U);
  EXPECT_EQ(one.rows.inputs.size(), one.rows.size() * kNetworkInputCount);
  EXPECT_EQ(one.rows.inputs, four.rows.inputs);
  EXPECT_EQ(one.rows.actions, four.rows.actions);
  EXPECT_TRUE(std::all_of(one.rows.actions.begin(), one.rows.actions.end(),
                          [](float action) { return std::abs(action) <= 1.0F; }));
}

TEST(PidDemonstrationRows, ComeFromEveryMazeAndFromDifferentEpisodes) {
  // The first route point of a row is the target here: (7, 1) is one cell from the start, (7, 2) two.
  const DemonstrationRows rows = demonstrations(env_config(), 4).rows;
  TrainEnv env(env_config(), {});
  std::vector<std::vector<float>> first_inputs;
  const std::vector<MazeGrid> mazes = {near_target(), with_target(demo_maze(), {7, 1})};
  for (std::uint64_t episode = 0; episode < 4; ++episode) {
    const TrainResetResult reset = start_episode(env, mazes[episode % 2], episode);
    const EpisodeStepper stepper(reset, [&env](const std::array<double, 2>& action) { return env.step(action); });
    first_inputs.push_back(network_input_of(stepper.input(), ObservationBuilder()));
  }
  auto from = rows.inputs.begin();
  for (const std::vector<float>& expected : first_inputs) {
    from = std::search(from, rows.inputs.end(), expected.begin(), expected.end());
    ASSERT_NE(from, rows.inputs.end());
  }
}

TEST(PidDemonstrationRows, LeaveOutEpisodesThatDoNotReachTheExit) {
  TrainEnvConfig config = env_config();
  config.time_limit_s = 0.2;
  const PidDemonstrations none = demonstrations(config, 2);
  EXPECT_EQ(none.kept_episodes, 0U);
  EXPECT_EQ(none.rows.size(), 0U);
}

TEST(BCTrainer, LearnsTheCommandsOfThePid) {
  const TempFolder folder;
  const DemonstrationRows rows = demonstrations(env_config(), 4).rows;
  BcSettings one_epoch;
  one_epoch.epochs = 1;
  BCTrainer little(ObservationScales{}, 1, one_epoch);
  BCTrainer much(ObservationScales{}, 1);
  EXPECT_THROW((void)much.save(folder.path(), kDate), std::logic_error);
  little.fit(rows, Json{{"kind", "test"}});
  much.fit(rows, Json{{"kind", "test"}});
  const auto saved_training = [&](const BCTrainer& trainer) {
    return read_json(metadata_file(folder.path(), trainer.save(folder.path(), kDate))).at("training");
  };
  const Json little_training = saved_training(little);
  const Json much_training = saved_training(much);
  EXPECT_LT(much_training.at("validation_loss").get<double>(), little_training.at("validation_loss").get<double>());
  EXPECT_EQ(much_training.at("source"), Json({{"kind", "test"}}));
  EXPECT_EQ(much_training.at("rows"), rows.size());
}

TEST(BCTrainer, NeedsTwoRows) {
  DemonstrationRows rows;
  rows.inputs.assign(kNetworkInputCount, 0.0F);
  rows.actions.assign(kActionCount, 0.0F);
  EXPECT_THROW(BCTrainer(ObservationScales{}).fit(rows, {}), std::invalid_argument);
}

// ------------------------------------------------------------------ step 2

PpoRows random_rows(std::size_t count) {
  TrainRandom random(20);
  const auto numbers = [&](std::size_t size, double std_dev) {
    std::vector<float> values(size);
    std::generate(values.begin(), values.end(), [&] { return static_cast<float>(random.normal(0.0, std_dev)); });
    return values;
  };
  return {numbers(count * kNetworkInputCount, 0.5), numbers(count * kActionCount, 0.4), numbers(count, 0.2),
          numbers(count, 1.0), numbers(count, 1.0)};
}

// The loss of PPO, written out for one row after another: the gradient must be its slope.
double ppo_loss(const ActorCritic& network, const PpoRows& rows, const std::vector<std::size_t>& row_numbers) {
  const PpoSettings settings;
  const auto count = static_cast<double>(row_numbers.size());
  double mean = 0.0;
  for (const std::size_t row : row_numbers) {
    mean += static_cast<double>(rows.advantages[row]) / count;
  }
  double variance = 0.0;
  for (const std::size_t row : row_numbers) {
    variance += std::pow(static_cast<double>(rows.advantages[row]) - mean, 2) / (count - 1.0);
  }
  double loss = 0.0;
  Mlp::Pass policy;
  Mlp::Pass value;
  for (const std::size_t row : row_numbers) {
    const float* input = rows.inputs.data() + row * kNetworkInputCount;
    network.policy.forward(input, 1, policy);
    network.value.forward(input, 1, value);
    const float log_probability_now = log_probability(rows.actions.data() + row * kActionCount,
                                                      policy.outputs().data(), network.log_std);
    const double ratio = std::exp(static_cast<double>(log_probability_now - rows.log_probabilities[row]));
    const double advantage = (static_cast<double>(rows.advantages[row]) - mean) / std::sqrt(variance);
    const double limited = std::clamp(ratio, 1.0 - settings.clip_range, 1.0 + settings.clip_range);
    loss -= std::min(ratio * advantage, limited * advantage) / count;
    const double error = static_cast<double>(value.outputs().front()) - static_cast<double>(rows.returns[row]);
    loss += settings.value_loss_weight * error * error / count;
  }
  return loss;
}

TEST(PpoUpdater, TheGradientOfManyRowsIsTheSlopeOfTheLoss) {
  // 700 of 900 rows in random order: more than one piece of the parallel work, and the last piece is not full.
  const PpoRows rows = random_rows(900);
  TrainRandom random(21);
  const std::vector<std::size_t> row_numbers = shuffled_batches(900, 700, random).front();
  const ActorCritic start = random_network(22);
  PpoSettings settings;
  settings.max_gradient_norm = 1e9;  // the gradient itself, not the limited one
  ActorCritic updated = start;
  const ActorCriticGradient gradient = PpoUpdater(updated, settings, 4).update(rows, row_numbers, true);

  constexpr float kStep = 1e-2F;
  const auto slope = [&](float& parameter, const ActorCritic& network) {
    const float value = parameter;
    parameter = value + kStep;
    const double above = ppo_loss(network, rows, row_numbers);
    parameter = value - kStep;
    const double below = ppo_loss(network, rows, row_numbers);
    parameter = value;
    return (above - below) / (2.0 * static_cast<double>(kStep));
  };
  ActorCritic network = start;
  for (const std::size_t i : {std::size_t{5}, std::size_t{800}, network.policy.parameters().size() - 1}) {
    EXPECT_NEAR(gradient.policy[i], slope(network.policy.parameters()[i], network), 2e-3) << i;
    EXPECT_NEAR(gradient.value[i / 2], slope(network.value.parameters()[i / 2], network), 2e-3) << i;
  }
  EXPECT_NEAR(gradient.log_std[1], slope(network.log_std[1], network), 2e-3);
}

TEST(PpoUpdater, EveryRowCountsOnce) {
  // The value loss is a mean over the rows, so the gradient of 700 rows is the mean of the gradients of 7 times 100.
  const PpoRows rows = random_rows(900);
  PpoSettings settings;
  settings.max_gradient_norm = 1e9;
  const auto value_gradient = [&](const std::vector<std::size_t>& row_numbers) {
    ActorCritic network = random_network(25);
    return PpoUpdater(network, settings, 4).update(rows, row_numbers, false).value;
  };
  TrainRandom random(26);
  const std::vector<std::size_t> row_numbers = shuffled_batches(900, 700, random).front();
  std::vector<double> expected(random_network(25).value.parameters().size(), 0.0);
  for (auto part = row_numbers.begin(); part != row_numbers.end(); part += 100) {
    const std::vector<float> gradient = value_gradient({part, part + 100});
    std::transform(gradient.begin(), gradient.end(), expected.begin(), expected.begin(),
                   [](float value, double sum) { return sum + static_cast<double>(value) / 7.0; });
  }
  const std::vector<float> gradient = value_gradient(row_numbers);
  for (std::size_t i = 0; i < gradient.size(); ++i) {
    ASSERT_NEAR(gradient[i], expected[i], 1e-6) << i;
  }
}

TEST(PpoUpdater, TheResultDoesNotDependOnTheNumberOfThreads) {
  const PpoRows rows = random_rows(900);
  const auto trained = [&](std::size_t thread_count) {
    ActorCritic network = random_network(23);
    PpoSettings settings;
    settings.epochs = 2;
    settings.batch_size = 700;
    TrainRandom random(24);
    PpoUpdater(network, settings, thread_count).train(rows, true, random);
    return network;
  };
  const ActorCritic one = trained(1);
  const ActorCritic four = trained(4);
  EXPECT_EQ(one.policy.parameters(), four.policy.parameters());
  EXPECT_EQ(one.value.parameters(), four.value.parameters());
  EXPECT_NE(one.policy.parameters(), random_network(23).policy.parameters());
}

TEST(PpoPlayer, GoesOnWithAnEpisodeInTheNextRollout) {
  const std::vector<MazeGrid> mazes = {near_target()};
  const ActorCritic network = random_network(8);
  PpoPlayer whole(env_config(), mazes, ObservationBuilder(), 3);
  PpoPlayer in_parts(env_config(), mazes, ObservationBuilder(), 3);
  const std::vector<float> expected = whole.play(network, 30, {}).rows.inputs;
  std::vector<float> inputs;
  for (int part = 0; part < 3; ++part) {
    const std::vector<float> part_inputs = in_parts.play(network, 10, {}).rows.inputs;
    inputs.insert(inputs.end(), part_inputs.begin(), part_inputs.end());
  }
  EXPECT_EQ(inputs, expected);
}

// A network that is all 0 but expects a reward of 1 from every observation on, in an environment where the rewards
// themselves are small. A step that ends the episode for good then has an advantage of about -1.
Rollout play_with_high_hopes(const MazeGrid& maze, double time_limit_s, int exit_hold_frames, std::size_t steps) {
  TrainEnvConfig config = env_config();
  config.time_limit_s = time_limit_s;
  config.exit_hold_frames = exit_hold_frames;
  config.wall_hit_penalty = 0.0;
  config.tilt_change_penalty_per_deg2 = 0.0;
  config.progress_reward_per_mm = 0.0;
  ActorCritic network;
  network.value.parameters().back() = 1.0F;
  const std::vector<MazeGrid> mazes = {maze};
  PpoPlayer player(config, mazes, ObservationBuilder(), 4);
  return player.play(network, steps, {});
}

float smallest_advantage(const Rollout& rollout) {
  return *std::min_element(rollout.rows.advantages.begin(), rollout.rows.advantages.end());
}

TEST(PpoPlayer, TheTimeLimitIsNotCountedAsALoss) {
  const Rollout rollout = play_with_high_hopes(demo_maze(), 0.3, 15, 60);
  ASSERT_GT(rollout.episodes.size(), 2U);
  EXPECT_FALSE(rollout.episodes.front().reached_exit);
  EXPECT_GT(smallest_advantage(rollout), -0.5F);
}

TEST(PpoPlayer, NothingMoreIsExpectedAfterTheExit) {
  const Rollout rollout = play_with_high_hopes(with_target(demo_maze(), {7, 1}), 120.0, 1, 600);
  ASSERT_GT(rollout.episodes.size(), 0U);
  EXPECT_TRUE(rollout.episodes.front().reached_exit);
  EXPECT_LT(smallest_advantage(rollout), -0.9F);
}

TEST(PpoPlayer, EveryEpisodeStartsDifferently) {
  const Rollout rollout = play_with_high_hopes(demo_maze(), 0.3, 15, 60);
  std::vector<std::vector<float>> first_inputs;
  std::size_t row = 0;
  for (const FinishedEpisode& episode : rollout.episodes) {
    const float* input = rollout.rows.inputs.data() + row * kNetworkInputCount;
    first_inputs.emplace_back(input, input + kNetworkInputCount);
    row += episode.step_count;
  }
  ASSERT_GT(first_inputs.size(), 2U);
  std::sort(first_inputs.begin(), first_inputs.end());
  EXPECT_EQ(std::adjacent_find(first_inputs.begin(), first_inputs.end()), first_inputs.end());
}

TEST(PpoPlayer, TheNetworkSeesWhatItsActionsDid) {
  const Rollout rollout = play_with_high_hopes(demo_maze(), 120.0, 15, 50);
  // The previous command (inputs 6 and 7) of a row is the action of the row before, limited to -1...1.
  const float full_tilt = static_cast<float>(env_config().max_tilt_deg / kDefaultTiltScaleDeg);
  int compared = 0;
  for (std::size_t row = 1; row < rollout.rows.size(); ++row) {
    const float seen = rollout.rows.inputs[row * kNetworkInputCount + 6];
    const float action = std::clamp(rollout.rows.actions[(row - 1) * kActionCount], -1.0F, 1.0F);
    if (seen != 0.0F) {  // 0 after frames without a route
      EXPECT_NEAR(seen, action * full_tilt, 1e-5);
      ++compared;
    }
  }
  EXPECT_GT(compared, 30);
}

TEST(PpoPlayer, TheRandomPartHasTheSizeOfLogStd) {
  ActorCritic network;  // the mean action is 0
  network.log_std = {-1.0F, -2.0F};
  const std::vector<MazeGrid> mazes = {demo_maze()};
  PpoPlayer player(env_config(), mazes, ObservationBuilder(), 5);
  const std::vector<float> actions = player.play(network, 2000, {}).rows.actions;
  for (std::size_t axis = 0; axis < kActionCount; ++axis) {
    double square_sum = 0.0;
    for (std::size_t i = axis; i < actions.size(); i += kActionCount) {
      square_sum += static_cast<double>(actions[i]) * static_cast<double>(actions[i]);
    }
    EXPECT_NEAR(std::sqrt(square_sum / 2000.0), std::exp(static_cast<double>(network.log_std[axis])), 0.03);
  }
}

TEST(PpoRows, AreAppendedColumnByColumn) {
  PpoRows rows{{1.0F}, {2.0F}, {3.0F}, {4.0F}, {5.0F}};
  rows.append({{10.0F}, {20.0F}, {30.0F}, {40.0F}, {50.0F}});
  EXPECT_EQ(rows.inputs, (std::vector<float>{1.0F, 10.0F}));
  EXPECT_EQ(rows.actions, (std::vector<float>{2.0F, 20.0F}));
  EXPECT_EQ(rows.log_probabilities, (std::vector<float>{3.0F, 30.0F}));
  EXPECT_EQ(rows.advantages, (std::vector<float>{4.0F, 40.0F}));
  EXPECT_EQ(rows.returns, (std::vector<float>{5.0F, 50.0F}));
}

PpoTrainerSettings small_training() {
  PpoTrainerSettings settings;
  settings.environment_count = 3;
  settings.steps_per_environment = 40;
  settings.warmup_steps = 120;  // the first rollout
  settings.ppo.batch_size = 50;
  settings.ppo.epochs = 2;
  return settings;
}

TEST(PPOTrainer, TrainsOnlyTheValueNetworkInTheWarmUp) {
  const TempFolder folder;
  const std::string start = save_policy(random_policy(9), folder.path());
  const std::vector<float> start_weights = load_policy_network(folder.path(), start).parameters();
  PPOTrainer trainer({near_target()}, start, folder.path(), env_config(), small_training());
  EXPECT_THROW((void)trainer.save(folder.path(), kDate, {}), std::logic_error);
  trainer.train(120);
  const std::string warm = trainer.save(folder.path(), kDate, {});
  EXPECT_EQ(load_policy_network(folder.path(), warm).parameters(), start_weights);
  trainer.train(240);
  const std::string trained = trainer.save(folder.path(), kDate, Json{{"maze", "near"}});
  EXPECT_NE(load_policy_network(folder.path(), trained).parameters(), start_weights);

  EXPECT_EQ(trained, "ppo-20261224-3");
  const Json training = read_json(metadata_file(folder.path(), trained)).at("training");
  EXPECT_EQ(training.at("start_model_version"), start);
  EXPECT_EQ(training.at("steps"), 240);
  EXPECT_EQ(training.at("source"), Json({{"maze", "near"}}));
  EXPECT_EQ(training.at("curve").size(), 2U);
  EXPECT_EQ(training.at("net_arch"), Json({{"pi", {64, 64}}, {"vf", {64, 64}}}));
}

TEST(PPOTrainer, TheSameSeedGivesTheSameModel) {
  const TempFolder folder;
  const std::string start = save_policy(random_policy(10), folder.path());
  const auto trained_weights = [&](std::uint64_t seed) {
    PpoTrainerSettings settings = small_training();
    settings.seed = seed;
    PPOTrainer trainer({near_target(), demo_maze()}, start, folder.path(), env_config(), settings);
    trainer.train(360);
    return load_policy_network(folder.path(), trainer.save(folder.path(), kDate, {})).parameters();
  };
  const std::vector<float> weights = trained_weights(1);
  EXPECT_EQ(trained_weights(1), weights);
  EXPECT_NE(trained_weights(2), weights);
}

TEST(PPOTrainer, StartsWithTheConfiguredRandomPart) {
  const TempFolder folder;
  const std::string start = save_policy(random_policy(12), folder.path());
  PpoTrainerSettings settings = small_training();
  settings.start_log_std = -1.5F;
  const PPOTrainer trainer({near_target()}, start, folder.path(), env_config(), settings);
  EXPECT_EQ(trainer.network().log_std, (ActionStd{-1.5F, -1.5F}));
}

TEST(PPOTrainer, EveryEnvironmentPlaysOtherEpisodes) {
  const TempFolder folder;
  const std::string start = save_policy(random_policy(13), folder.path());
  TrainEnvConfig config = env_config();
  config.time_limit_s = 0.5;
  const auto first_point = [&](std::size_t environment_count) {
    PpoTrainerSettings settings = small_training();
    settings.environment_count = environment_count;
    PPOTrainer trainer({demo_maze()}, start, folder.path(), config, settings);
    trainer.train(1);
    return trainer.curve().front();
  };
  const CurvePoint one = first_point(1);
  const CurvePoint two = first_point(2);
  ASSERT_GT(one.episode_count, 0U);
  EXPECT_NE(one.mean_reward, two.mean_reward);  // two copies of the same episodes would have the same mean
}

TEST(PPOTrainer, NeedsAMazeAndAModel) {
  const TempFolder folder;
  const std::string start = save_policy(random_policy(11), folder.path());
  EXPECT_THROW(PPOTrainer({}, start, folder.path(), env_config()), std::invalid_argument);
  EXPECT_THROW(PPOTrainer({near_target()}, "bc-20261224-7", folder.path(), env_config()), ModelLoadError);
}

// ------------------------------------------------------------------ the evaluation

TEST(EvaluateModel, ReportsTheExitThePidAndEveryTarget) {
  Json data = to_json(load_training_config(config_dir() / "training.json"));
  data["demonstration_episodes"] = 1;  // not used here, but the evaluation seeds must be above theirs
  data["mazes"] = {{{"file", "shared/mazes/demo.json"}, {"extra_targets", Json::array()}}};
  data["evaluation"] = {{"first_seed", 1000}, {"exit_runs", 2}, {"comparison_runs", 1}, {"runs_per_target", 1}};
  TrainEnvConfig config = env_config();
  config.time_limit_s = 6.0;  // enough for some of the targets
  AIController controller(repo_dir() / "auto-controller" / "ai" / "models");
  controller.load("ppo-20261201-2");
  const Json evaluation = evaluate_model(controller, training_config_from_json(data), config, repo_dir(), 4);
  const Json& maze = evaluation.at("mazes").at(0);
  EXPECT_EQ(maze.at("d_r1").at("ai").at("runs"), 2);
  EXPECT_EQ(maze.at("d_r2").at("ai").at("runs"), 1);
  EXPECT_EQ(maze.at("d_r2").at("pid").at("runs"), 1);
  ASSERT_EQ(maze.at("targets").size(), 63U);
  EXPECT_EQ(maze.at("d_r1").at("ai").at("reached_exit"), 0);

  // A target has the results of its own runs: the first target the model reached, and the ones next to it in the list.
  const Json& targets = maze.at("targets");
  const auto reached = std::find_if(targets.begin(), targets.end(),
                                    [](const Json& target) { return target.at("reached") == 1; });
  ASSERT_NE(reached, targets.end());
  const auto first = static_cast<std::size_t>(std::distance(targets.begin(), reached));
  const Evaluator evaluator(config);
  for (std::size_t i = first > 0 ? first - 1 : 0; i < std::min(first + 2, targets.size()); ++i) {
    const Cell cell{targets.at(i).at("row").get<int>(), targets.at(i).at("col").get<int>()};
    const RunResult run = evaluator.run(controller, {{demo_maze(), 1000, cell}}).front();
    EXPECT_EQ(targets.at(i).at("reached"), run.reached_exit ? 1 : 0) << cell.row << ", " << cell.col;
    EXPECT_EQ(targets.at(i).at("median_time_s"), run.time_s) << cell.row << ", " << cell.col;
  }
}

}  // namespace
}  // namespace ondos::auto_controller
