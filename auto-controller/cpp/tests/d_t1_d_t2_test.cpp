// Tests of D-T1 and D-T2 themselves (run_test/d_t1_d_t2.cpp): when they pass, when they fail, the numbers they print
// and the inputs they refuse. They start from the params.json of the fixtures, with fewer runs.
#include <gtest/gtest.h>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iomanip>
#include <random>
#include <sstream>
#include <string>
#include <system_error>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/evaluator.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "pid_test_inputs.h"
#include "run_test/d_t1_d_t2.h"

namespace ondos::auto_controller::test_runner {
namespace {

namespace fs = std::filesystem;

// A model that was trained with one exit only, and a target in the demo maze that it misses and the PID reaches (the
// model reaches it with 5 of 300 seeds, not with the first ones of the fixtures).
constexpr char kOneExitModel[] = "ppo-20261201-2";
constexpr Cell kMissedCell{1, 0};

fs::path demo_maze_file() { return fs::path(ONDOS_REPO_DIR) / "shared" / "mazes" / "demo.json"; }
Json json_from(const fs::path& path) {
  std::ifstream file(path);
  return Json::parse(file);
}
Json cell_json(Cell cell) { return {{"row", cell.row}, {"col", cell.col}}; }

struct Outcome {
  bool passed = false;
  int failed_count = 0;
  std::string out;
};

class ModelTests : public ::testing::Test {
 protected:
  void SetUp() override {
    folder_ = fs::temp_directory_path() / ("ondos_d_t1_d_t2_" + std::to_string(std::random_device{}()));
    fs::create_directories(folder_);
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove_all(folder_, ignored);
  }

  static Json fixture(const std::string& test_id) {
    return json_from(fs::path(ONDOS_MODULE_DIR) / "fixtures" / test_id / "params.json");
  }
  // D-T1 without other targets.
  static Json d_t1_params(int runs) {
    Json params = fixture("D-T1");
    params["runs"] = runs;
    params["min_reached_exit"] = runs;
    params.erase("other_targets");
    return params;
  }
  static Json d_t1_params_with_target(const Json& target_cell) {
    Json params = d_t1_params(1);
    params["other_targets"] = fixture("D-T1").at("other_targets");
    params["other_targets"]["runs_per_target"] = 1;
    params["other_targets"]["target_cells"] = Json::array({target_cell});
    return params;
  }
  static Json d_t2_params(int cases) {
    Json params = fixture("D-T2");
    params["cases"] = cases;
    return params;
  }

  Outcome run(void (*test)(TestContext&), const Json& params) {
    std::ofstream(folder_ / "params.json") << params;
    TestContext context("D-T", folder_, "localhost", 0);
    ::testing::internal::CaptureStdout();
    test(context);
    return {context.all_passed(), context.failed_count(), ::testing::internal::GetCapturedStdout()};
  }

  fs::path folder_;
};

void expect_line(const Outcome& outcome, const std::string& text) {
  EXPECT_NE(outcome.out.find(text), std::string::npos) << "no '" << text << "' in\n" << outcome.out;
}

// The reports of the Evaluator for the first runs of the fixtures (the demo maze, seeds from 1000).
struct ExpectedReports {
  explicit ExpectedReports(std::uint64_t run_count) {
    const TrainEnvConfig config =
        load_train_env_config(fs::path(ONDOS_MODULE_DIR) / "ai" / "config" / "train_env.json");
    std::vector<Scenario> scenarios;
    for (std::uint64_t number = 0; number < run_count; ++number) {
      scenarios.push_back({MazeGrid::load(demo_maze_file()), 1000 + number, std::nullopt});
    }
    AIController controller{fs::path(ONDOS_MODELS_DIR)};
    controller.load();
    ai = Evaluator::report(Evaluator(config).run(controller, scenarios));
    const PidGains gains = gains_from(
        json_from(fs::path(ONDOS_MODULE_DIR) / "fixtures" / "D-T2" / "params.json").at("pid_settings"));
    pid = Evaluator::report(Evaluator(config).run(PIDController(gains, config.max_tilt_deg), scenarios));
  }

  EvaluationReport ai;
  EvaluationReport pid;
};

std::string numbers(const EvaluationReport& report) {
  std::ostringstream text;
  text << std::fixed << std::setprecision(2) << "median time " << report.median_time_s << " s, mean wall hits "
       << std::setprecision(1) << report.mean_wall_hits << ", mean tilt change " << std::setprecision(2)
       << report.mean_tilt_change_deg << " deg";
  return text.str();
}

TEST_F(ModelTests, DT1PassesWhenEnoughRunsReachTheExit) {
  const Outcome outcome = run(run_d_t1, d_t1_params(3));
  EXPECT_TRUE(outcome.passed) << outcome.out;
  std::ostringstream median;
  median << std::fixed << std::setprecision(2) << ExpectedReports(3).ai.median_time_s;
  expect_line(outcome, "PASS  at least 3 of 3 runs reach the exit within 120 s  (3 reached, median time " +
                           median.str() + " s, model ");
  expect_line(outcome, "maze demo, seeds 1000...1002)");
}

TEST_F(ModelTests, DT1FailsWhenTooFewRunsReachTheExit) {
  Json params = d_t1_params(1);
  params["min_reached_exit"] = 2;
  const Outcome outcome = run(run_d_t1, params);
  EXPECT_FALSE(outcome.passed);
  expect_line(outcome, "FAIL  at least 2 of 1 runs reach the exit");
}

TEST_F(ModelTests, DT1ReportsOtherTargetsWithoutJudgingThem) {
  Json params = d_t1_params_with_target(cell_json(kMissedCell));
  params["model_version"] = kOneExitModel;
  const Outcome outcome = run(run_d_t1, params);
  EXPECT_TRUE(outcome.passed) << outcome.out;
  expect_line(outcome, "target (1, 0): AI success rate 0.00 (0/1), median time 120.00 s");
  expect_line(outcome, "PID success rate 1.00 (1/1), median time ");
}

TEST_F(ModelTests, DT1SaysWhichOtherTargetCannotBePlayed) {
  // A target outside the maze, for example because params.json names another maze file.
  const Outcome outcome = run(run_d_t1, d_t1_params_with_target(cell_json({8, 0})));
  EXPECT_TRUE(outcome.passed) << outcome.out;
  expect_line(outcome, "target (8, 0): not played, target cell (8, 0) is outside maze demo");
}

TEST_F(ModelTests, DT2PassesWhenTheAiIsFasterThanThePid) {
  const Outcome outcome = run(run_d_t2, d_t2_params(2));
  EXPECT_TRUE(outcome.passed) << outcome.out;
  expect_line(outcome, "maze demo, seeds 1000...1001, the same cases for both");
  expect_line(outcome, "PASS  AI success rate >= PID success rate  (AI 1.00 (2/2), PID 1.00 (2/2))");
  expect_line(outcome, "PASS  AI median time < PID median time  (AI ");
  // The test computes its numbers itself; they are the ones of the Evaluator on the same cases.
  const ExpectedReports expected(2);
  expect_line(outcome, ": success rate 1.00 (2/2), " + numbers(expected.ai));
  expect_line(outcome, "PID: success rate 1.00 (2/2), " + numbers(expected.pid));
}

TEST_F(ModelTests, DT2FailsWhenTheAiIsSlowerThanThePid) {
  // The bc model learned from the PID with the gains of the fixture; a stronger PID is faster than both.
  Json params = d_t2_params(2);
  params["model_version"] = "bc-20261201-1";
  params["pid_settings"]["pid_kp_deg_per_mm"] = 0.08;
  const Outcome outcome = run(run_d_t2, params);
  EXPECT_EQ(outcome.failed_count, 1) << outcome.out;
  expect_line(outcome, "FAIL  AI median time < PID median time");
}

TEST_F(ModelTests, DT2FailsWhenTheAiReachesTheExitLessOften) {
  // The demo maze with its exit in the cell that the saved model misses. The maze file is in the input folder.
  Json maze = json_from(demo_maze_file());
  const BoardPoint exit_mm = MazeGrid::from_json(maze).cell_centre_mm(kMissedCell);
  maze["exit_cell"] = cell_json(kMissedCell);
  maze["exit_x_mm"] = exit_mm.x_mm;
  maze["exit_y_mm"] = exit_mm.y_mm;
  std::ofstream(folder_ / "maze.json") << maze;
  Json params = d_t2_params(1);
  params["maze_file"] = "maze.json";
  params["model_version"] = kOneExitModel;
  const Outcome outcome = run(run_d_t2, params);
  EXPECT_FALSE(outcome.passed);
  expect_line(outcome, "FAIL  AI success rate >= PID success rate  (AI 0.00 (0/1), PID 1.00 (1/1))");
}

TEST_F(ModelTests, AnInputThatCannotBeUsedIsOneFailedCheck) {
  struct Case {
    void (*test)(TestContext&);
    std::function<void(Json&)> change;
    std::string line;
  };
  const std::vector<Case> cases = {
      {run_d_t1, [](Json& p) { p.erase("runs"); }, "FAIL  params.json has the inputs of the test"},
      {run_d_t1, [](Json& p) { p["runs"] = 0; }, "runs must be at least 1"},
      {run_d_t1, [](Json& p) { p["runs"] = 1.5; }, "runs must be a whole number of at least 0, got 1.5"},
      {run_d_t1, [](Json& p) { p["first_seed"] = -1; }, "first_seed must be a whole number of at least 0, got -1"},
      {run_d_t1, [](Json& p) { p["min_reached_exit"] = "1"; }, "min_reached_exit must be a whole number"},
      {run_d_t1, [](Json& p) { p["other_targets"] = Json::object(); }, "FAIL  params.json has the inputs"},
      {run_d_t1, [](Json& p) { p = d_t1_params_with_target({{"row", 4294967296}, {"col", 0}}); },
       "row is too large for a cell: 4294967296"},
      {run_d_t1, [](Json& p) { p["maze_file"] = "missing.json"; }, "FAIL  the maze file can be used"},
      {run_d_t1, [](Json& p) { p["model_version"] = "ppo-20990101-1"; }, "FAIL  a saved model is loaded"},
      {run_d_t2, [](Json& p) { p.erase("cases"); }, "FAIL  params.json has the inputs of the test"},
      {run_d_t2, [](Json& p) { p["pid_settings"].erase("pid_kp_deg_per_mm"); }, "FAIL  PID settings are valid"},
      {run_d_t2, [](Json& p) { p["pid_settings"]["pid_kd_deg_per_mm_s"] = "x"; }, "FAIL  PID settings are valid"},
  };
  for (const Case& item : cases) {
    Json params = item.test == run_d_t1 ? d_t1_params(1) : d_t2_params(1);
    item.change(params);
    SCOPED_TRACE(params.dump());
    const Outcome outcome = run(item.test, params);
    EXPECT_EQ(outcome.failed_count, 1) << outcome.out;
    expect_line(outcome, item.line);
  }
}

TEST_F(ModelTests, AMazeThatTrainEnvRefusesIsOneFailedCheck) {
  Json maze = json_from(demo_maze_file());
  maze["exit_cell"] = maze["start_cell"];
  std::ofstream(folder_ / "maze.json") << maze;
  Json params = d_t1_params(1);
  params["maze_file"] = "maze.json";
  const Outcome outcome = run(run_d_t1, params);
  EXPECT_EQ(outcome.failed_count, 1) << outcome.out;
  expect_line(outcome, "FAIL  TrainEnv accepts maze demo  (maze demo is not valid)");
}

}  // namespace
}  // namespace ondos::auto_controller::test_runner
