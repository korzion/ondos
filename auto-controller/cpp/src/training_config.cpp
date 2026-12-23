#include "ondos/auto_controller/training_config.h"

#include <algorithm>
#include <fstream>
#include <initializer_list>
#include <ios>
#include <limits>
#include <stdexcept>
#include <string>
#include <utility>

#include "ondos/auto_controller/maze_target.h"
#include "ondos/auto_controller/ppo_trainer.h"

namespace ondos::auto_controller {
namespace {

constexpr char kCommentKey[] = "$comment";  // a JSON file has no comments; this key holds the explanation

[[noreturn]] void refuse(const std::string& problem) { throw std::invalid_argument("training config: " + problem); }

// An object with exactly these fields; a typo in a name must not be ignored silently.
void check_fields(const Json& data, const std::string& what, std::initializer_list<const char*> names) {
  if (!data.is_object()) {
    refuse(what + " must be an object");
  }
  for (const char* name : names) {
    if (!data.contains(name)) {
      refuse(what + " needs the field " + name);
    }
  }
  for (const auto& item : data.items()) {
    const bool is_known = std::any_of(names.begin(), names.end(), [&](const char* name) { return item.key() == name; });
    if (!is_known && item.key() != kCommentKey) {
      refuse(what + " has the unknown field " + item.key());
    }
  }
}

std::uint64_t whole_number(const Json& data, const char* name) {
  const Json& value = data.at(name);
  if (!value.is_number_integer() || value < 0) {
    refuse(std::string(name) + " must be a whole number of 0 or more");
  }
  return value.get<std::uint64_t>();
}

std::size_t count(const Json& data, const char* name) {
  const std::uint64_t number = whole_number(data, name);
  if (number == 0) {
    refuse(std::string(name) + " must be at least 1");
  }
  return static_cast<std::size_t>(number);
}

int cell_index(const Json& data, const char* name) {
  const std::uint64_t index = whole_number(data, name);
  if (index > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
    refuse(std::string(name) + " is too large for a cell");
  }
  return static_cast<int>(index);
}

double number(const Json& data, const char* name) {
  if (!data.at(name).is_number()) {
    refuse(std::string(name) + " must be a number");
  }
  return data.at(name).get<double>();
}

TrainingMaze training_maze(const Json& data) {
  check_fields(data, "a maze", {"file", "extra_targets"});
  if (!data.at("file").is_string() || !data.at("extra_targets").is_array()) {
    refuse("a maze needs a file name and a list of extra_targets");
  }
  TrainingMaze maze;
  maze.file = std::filesystem::u8path(data.at("file").get<std::string>());
  for (const Json& target : data.at("extra_targets")) {
    check_fields(target, "an extra target", {"row", "col", "copies"});
    maze.extra_targets.push_back({{cell_index(target, "row"), cell_index(target, "col")}, count(target, "copies")});
  }
  return maze;
}

PidGains pid_gains(const Json& data) {
  check_fields(data, "pid_settings",
               {"pid_kp_deg_per_mm", "pid_ki_deg_per_mm_per_s", "pid_kd_deg_per_mm_s", "pid_integral_limit_deg"});
  return {number(data, "pid_kp_deg_per_mm"), number(data, "pid_ki_deg_per_mm_per_s"),
          number(data, "pid_kd_deg_per_mm_s"), number(data, "pid_integral_limit_deg")};
}

}  // namespace

TrainingConfig training_config_from_json(const Json& data) {
  check_fields(data, "the file",
               {"seed", "demonstration_episodes", "ppo_steps", "mazes", "pid_settings", "evaluation"});
  TrainingConfig config;
  config.seed = whole_number(data, "seed");
  config.demonstration_episodes = count(data, "demonstration_episodes");
  config.ppo_steps = count(data, "ppo_steps");
  if (!data.at("mazes").is_array() || data.at("mazes").empty()) {
    refuse("mazes must be a list with at least one maze");
  }
  for (const Json& maze : data.at("mazes")) {
    config.mazes.push_back(training_maze(maze));
  }
  config.pid_gains = pid_gains(data.at("pid_settings"));

  const Json& evaluation = data.at("evaluation");
  check_fields(evaluation, "evaluation", {"first_seed", "exit_runs", "comparison_runs", "runs_per_target"});
  config.evaluation_first_seed = whole_number(evaluation, "first_seed");
  config.exit_runs = count(evaluation, "exit_runs");
  config.comparison_runs = count(evaluation, "comparison_runs");
  config.runs_per_target = count(evaluation, "runs_per_target");
  // The demonstrations and the environments of PPO count their seeds up from seed.
  const std::size_t used_seeds = std::max(config.demonstration_episodes, PpoTrainerSettings{}.environment_count);
  if (config.evaluation_first_seed < config.seed + used_seeds) {
    refuse("evaluation.first_seed must be above the seeds of the training (seed ... seed + " +
           std::to_string(used_seeds - 1) + ")");
  }
  if (config.comparison_runs > config.exit_runs) {
    refuse("evaluation.comparison_runs are the first of the exit_runs, so there cannot be more of them");
  }
  return config;
}

Json to_json(const TrainingConfig& config) {
  Json mazes = Json::array();
  for (const TrainingMaze& maze : config.mazes) {
    Json extra_targets = Json::array();
    for (const ExtraTarget& extra : maze.extra_targets) {
      extra_targets.push_back({{"row", extra.cell.row}, {"col", extra.cell.col}, {"copies", extra.copies}});
    }
    mazes.push_back({{"file", maze.file.generic_u8string()}, {"extra_targets", std::move(extra_targets)}});
  }
  return {{"seed", config.seed},
          {"demonstration_episodes", config.demonstration_episodes},
          {"ppo_steps", config.ppo_steps},
          {"mazes", std::move(mazes)},
          {"pid_settings",
           {{"pid_kp_deg_per_mm", config.pid_gains.pid_kp_deg_per_mm},
            {"pid_ki_deg_per_mm_per_s", config.pid_gains.pid_ki_deg_per_mm_per_s},
            {"pid_kd_deg_per_mm_s", config.pid_gains.pid_kd_deg_per_mm_s},
            {"pid_integral_limit_deg", config.pid_gains.pid_integral_limit_deg}}},
          {"evaluation",
           {{"first_seed", config.evaluation_first_seed},
            {"exit_runs", config.exit_runs},
            {"comparison_runs", config.comparison_runs},
            {"runs_per_target", config.runs_per_target}}}};
}

TrainingConfig load_training_config(const std::filesystem::path& path) {
  std::ifstream file(path, std::ios::binary);
  if (!file) {
    throw std::runtime_error("cannot read " + path.u8string());
  }
  const Json data = Json::parse(file, nullptr, /*allow_exceptions=*/false);
  if (data.is_discarded()) {
    throw std::runtime_error(path.u8string() + " is not JSON");
  }
  return training_config_from_json(data);
}

std::vector<MazeGrid> mazes_for_training(const TrainingConfig& config, const std::filesystem::path& repo_dir) {
  std::vector<MazeGrid> mazes;
  for (const TrainingMaze& entry : config.mazes) {
    const MazeGrid maze = MazeGrid::load(repo_dir / entry.file);
    for (const Cell& target : possible_targets(maze)) {
      mazes.push_back(with_target(maze, target));
    }
    for (const ExtraTarget& extra : entry.extra_targets) {
      mazes.insert(mazes.end(), extra.copies, with_target(maze, extra.cell));
    }
  }
  return mazes;
}

}  // namespace ondos::auto_controller
