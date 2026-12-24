#include "run_test/d_t1_d_t2.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <iostream>
#include <limits>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/evaluator.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/cell.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "pid_test_inputs.h"

namespace ondos::auto_controller::test_runner {
namespace {

namespace fs = std::filesystem;

// An input the test cannot use: the check that fails and why.
struct RefusedInput {
  std::string check;
  std::string detail;
};

// read(); an exception becomes a RefusedInput of this check.
template <typename Read>
auto required(const std::string& check, Read read) -> decltype(read()) {
  try {
    return read();
  } catch (const std::exception& error) {
    throw RefusedInput{check, error.what()};
  }
}

fs::path repo_dir() { return fs::path(ONDOS_MODULE_DIR).parent_path(); }

// ------------------------------------------------------------------ params.json

// A whole number of at least 0; get<int>() would take 99.7 as 99.
std::uint64_t whole_number(const Json& params, const char* name) {
  const Json& value = params.at(name);
  if (!value.is_number_unsigned()) {
    throw std::invalid_argument(std::string(name) + " must be a whole number of at least 0, got " + value.dump());
  }
  return value.get<std::uint64_t>();
}

// The number of runs; no runs have no median time.
std::uint64_t run_count(const Json& params, const char* name) {
  const std::uint64_t count = whole_number(params, name);
  if (count == 0) {
    throw std::invalid_argument(std::string(name) + " must be at least 1");
  }
  return count;
}

// A row or a column of a cell; a larger number would become another cell in an int.
int cell_index(const Json& cell, const char* name) {
  const std::uint64_t index = whole_number(cell, name);
  if (index > static_cast<std::uint64_t>(std::numeric_limits<int>::max())) {
    throw std::invalid_argument(std::string(name) + " is too large for a cell: " + std::to_string(index));
  }
  return static_cast<int>(index);
}

// The fields D-T1 and D-T2 share.
struct Inputs {
  std::string maze_file;
  std::optional<std::string> model_version;  // empty: the newest model
  std::uint64_t first_seed = 0;
  std::uint64_t runs = 0;
};

Inputs inputs_from(const Json& params, const char* runs_name) {
  Inputs inputs;
  inputs.maze_file = params.at("maze_file").get<std::string>();
  if (!params.at("model_version").is_null()) {
    inputs.model_version = params.at("model_version").get<std::string>();
  }
  inputs.first_seed = whole_number(params, "first_seed");
  inputs.runs = run_count(params, runs_name);
  return inputs;
}

// Targets other than the exit, which D-T1 reports but does not judge (D-R1 is about the exit).
struct OtherTargets {
  std::vector<Cell> cells;
  std::uint64_t runs_per_target = 0;
  PidGains pid_gains;
};

OtherTargets other_targets_from(const Json& params) {
  OtherTargets targets;
  if (!params.contains("other_targets")) {
    return targets;
  }
  const Json& fields = params.at("other_targets");
  for (const Json& cell : fields.at("target_cells")) {
    targets.cells.push_back({cell_index(cell, "row"), cell_index(cell, "col")});
  }
  targets.runs_per_target = run_count(fields, "runs_per_target");
  targets.pid_gains = gains_from(fields.at("pid_settings"));
  return targets;
}

// ------------------------------------------------------------------ the parts the tests play with

// The maze file: a name in the fixture folder, or a path from the repository root (e.g. shared/mazes/).
MazeGrid load_maze(const TestContext& t, const std::string& name) {
  return required("the maze file can be used", [&] {
    const fs::path in_fixture = t.fixture_dir() / fs::u8path(name);
    return MazeGrid::load(fs::exists(in_fixture) ? in_fixture : repo_dir() / fs::u8path(name));
  });
}

AIController load_model(const std::optional<std::string>& model_version) {
  return required("a saved model is loaded", [&] {
    AIController controller{fs::path(ONDOS_MODELS_DIR)};
    controller.load(model_version);
    return controller;
  });
}

TrainEnvConfig load_config() {
  return load_train_env_config(repo_dir() / "auto-controller" / "ai" / "config" / "train_env.json");
}

// ASSUMPTION (#68): D-T1 says "fixed seeds" and D-T2 "same 20 maze/seed cases" without naming them. The seeds count up
// from first_seed. D-T2 names no maze either; the demo step 5 says "on the demo maze", and params.json points to it.
std::vector<Scenario> scenarios_for(const MazeGrid& maze, std::uint64_t first_seed, std::uint64_t runs,
                                    std::optional<Cell> target_cell = std::nullopt) {
  std::vector<Scenario> scenarios;
  for (std::uint64_t number = 0; number < runs; ++number) {
    scenarios.push_back({maze, first_seed + number, target_cell});
  }
  return scenarios;
}

// Plays the scenarios. The numbers of D-R1 and D-R2 are computed here from the single runs and not taken from
// Evaluator::report: the test computes its result itself.
template <typename Controller>
EvaluationReport play(const TrainEnvConfig& config, const Controller& controller,
                      const std::vector<Scenario>& scenarios) {
  std::vector<RunResult> runs;
  try {
    runs = Evaluator(config).run(controller, scenarios);
  } catch (const std::invalid_argument& error) {  // a maze TrainEnv refuses, or a target that cannot be played
    throw RefusedInput{"TrainEnv accepts maze " + scenarios.front().maze.maze_id(), error.what()};
  }
  const auto count = static_cast<double>(runs.size());
  EvaluationReport report;
  std::vector<double> times_s;
  for (const RunResult& result : runs) {
    report.reached_exit += result.reached_exit ? 1U : 0U;
    report.mean_wall_hits += static_cast<double>(result.wall_hits) / count;
    report.mean_tilt_change_deg += result.tilt_change_deg / count;
    times_s.push_back(result.time_s);
  }
  std::sort(times_s.begin(), times_s.end());
  report.runs = runs.size();
  report.success_rate = static_cast<double>(report.reached_exit) / count;
  report.median_time_s = (times_s[(runs.size() - 1) / 2] + times_s[runs.size() / 2]) / 2.0;
  return report;
}

// ------------------------------------------------------------------ the output

// The value as printf writes it ("%.2f", "%g").
std::string number_text(const char* format, double value) {
  constexpr std::size_t kTextSize = 64;
  char text[kTextSize];
  std::snprintf(text, sizeof text, format, value);
  return text;
}

std::string reached_text(const EvaluationReport& report) {
  return std::to_string(report.reached_exit) + "/" + std::to_string(report.runs);
}

std::string report_text(const EvaluationReport& report) {
  return "success rate " + number_text("%.2f", report.success_rate) + " (" + reached_text(report) + "), median time " +
         number_text("%.2f", report.median_time_s) + " s, mean wall hits " +
         number_text("%.1f", report.mean_wall_hits) + ", mean tilt change " +
         number_text("%.2f", report.mean_tilt_change_deg) + " deg";
}

std::string scenarios_text(const std::vector<Scenario>& scenarios) {
  return "maze " + scenarios.front().maze.maze_id() + ", seeds " + std::to_string(scenarios.front().seed) + "..." +
         std::to_string(scenarios.back().seed);
}

// ------------------------------------------------------------------ D-T1 and D-T2

constexpr const char* kParamsCheck = "params.json has the inputs of the test";

// Prints how the AI and the PID play the other targets. Nothing here fails the test, also not a target that cannot be
// played (the cells may belong to another maze file).
void report_other_targets(const TrainEnvConfig& config, const AIController& ai, const MazeGrid& maze,
                          std::uint64_t first_seed, const OtherTargets& targets) {
  if (targets.cells.empty()) {
    return;
  }
  std::cout << "  other targets, " << targets.runs_per_target
            << " runs each (reported only, D-R1 is about the exit):" << std::endl;
  const PIDController pid(targets.pid_gains, config.max_tilt_deg);
  for (const Cell target : targets.cells) {
    const std::vector<Scenario> scenarios = scenarios_for(maze, first_seed, targets.runs_per_target, target);
    std::cout << "  target (" << target.row << ", " << target.col << "): ";
    try {
      const EvaluationReport ai_report = play(config, ai, scenarios);
      const EvaluationReport pid_report = play(config, pid, scenarios);
      std::cout << "AI " << report_text(ai_report) << "\n                 PID " << report_text(pid_report)
                << std::endl;
    } catch (const RefusedInput& refused) {
      std::cout << "not played, " << refused.detail << std::endl;
    }
  }
}

void d_t1(TestContext& t) {
  struct Params {
    Inputs inputs;
    std::uint64_t min_reached_exit = 0;
    OtherTargets other_targets;
  };
  const Params params = required(kParamsCheck, [&] {
    const Json json = t.load_json("params.json");
    return Params{inputs_from(json, "runs"), whole_number(json, "min_reached_exit"), other_targets_from(json)};
  });
  const MazeGrid maze = load_maze(t, params.inputs.maze_file);
  const AIController ai = load_model(params.inputs.model_version);
  const TrainEnvConfig config = load_config();

  const std::vector<Scenario> scenarios = scenarios_for(maze, params.inputs.first_seed, params.inputs.runs);
  const EvaluationReport report = play(config, ai, scenarios);
  t.check("at least " + std::to_string(params.min_reached_exit) + " of " + std::to_string(report.runs) +
              " runs reach the exit within " + number_text("%g", config.time_limit_s) + " s",
          report.reached_exit >= params.min_reached_exit,
          std::to_string(report.reached_exit) + " reached, median time " + number_text("%.2f", report.median_time_s) +
              " s, model " + *ai.model_version() + ", " + scenarios_text(scenarios));
  report_other_targets(config, ai, maze, params.inputs.first_seed, params.other_targets);
}

void d_t2(TestContext& t) {
  const Json json = required(kParamsCheck, [&] { return t.load_json("params.json"); });
  const Inputs inputs = required(kParamsCheck, [&] { return inputs_from(json, "cases"); });
  const PidGains gains = required("PID settings are valid", [&] { return gains_from(json.at("pid_settings")); });
  const std::vector<Scenario> scenarios =
      scenarios_for(load_maze(t, inputs.maze_file), inputs.first_seed, inputs.runs);
  const AIController ai = load_model(inputs.model_version);
  const TrainEnvConfig config = load_config();

  const EvaluationReport ai_report = play(config, ai, scenarios);
  const EvaluationReport pid_report = play(config, PIDController(gains, config.max_tilt_deg), scenarios);
  std::cout << "  " << scenarios_text(scenarios) << ", the same cases for both\n"
            << "  AI " << *ai.model_version() << ": " << report_text(ai_report) << "\n"
            << "  PID: " << report_text(pid_report) << std::endl;
  t.check("AI success rate >= PID success rate", ai_report.reached_exit >= pid_report.reached_exit,
          "AI " + number_text("%.2f", ai_report.success_rate) + " (" + reached_text(ai_report) + "), PID " +
              number_text("%.2f", pid_report.success_rate) + " (" + reached_text(pid_report) + ")");
  t.check("AI median time < PID median time", ai_report.median_time_s < pid_report.median_time_s,
          "AI " + number_text("%.2f", ai_report.median_time_s) + " s, PID " +
              number_text("%.2f", pid_report.median_time_s) + " s");
}

// An input that cannot be used is one failed check.
void run(TestContext& t, void (*test)(TestContext&)) {
  try {
    test(t);
  } catch (const RefusedInput& refused) {
    t.check(refused.check, false, refused.detail);
  }
}

}  // namespace

void run_d_t1(TestContext& t) { run(t, d_t1); }
void run_d_t2(TestContext& t) { run(t, d_t2); }

}  // namespace ondos::auto_controller::test_runner
