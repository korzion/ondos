#include "run_test/d_t7.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>

#include "ondos/auto_controller/train_env.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "run_test/train_env_inputs.h"

namespace ondos::auto_controller::test_runner {
namespace {

// D4: a positive tilt_x moves the ball to +x, a positive tilt_y to +y.
constexpr std::array<const char*, 2> kAxisNames = {"x", "y"};

struct Params {
  std::string maze_file;
  double tilt_deg = 0.0;
  double duration_s = 0.0;
  double min_move_mm = 0.0;
  std::uint64_t seed = 0;
  bool randomize = false;
};

// How far the ball moved on the tilted axis and on the other one.
struct Movement {
  double towards_mm = 0.0;
  double sideways_mm = 0.0;
};

Params params_from(const Json& json) {
  Params params;
  params.maze_file = json.at("maze_file").get<std::string>();
  params.tilt_deg = json.at("tilt_deg").get<double>();
  params.duration_s = json.at("duration_s").get<double>();
  params.min_move_mm = json.at("min_move_mm").get<double>();
  params.seed = whole_number(json, "seed");
  params.randomize = json.at("randomize").get<bool>();
  return params;
}

// Steps that hold the tilt for duration_s. The episode ends at the time limit, so a longer hold needs no more steps.
int step_count(double duration_s, double time_limit_s, double step_dt_s) {
  return static_cast<int>(std::ceil(std::clamp(duration_s, 0.0, time_limit_s) / step_dt_s));
}

// Holds the positive target tilt on one axis, and 0 on the other, from the start of an episode.
Movement roll(TrainEnv& env, const MazeGrid& maze, const Params& params, std::size_t axis) {
  const TrainResetResult start = env.reset(params.seed, {maze, params.randomize});
  const int steps = step_count(params.duration_s, env.config().time_limit_s,
                               start.info.env_params.at("step_dt_s").get<double>());
  std::array<double, 2> action_deg{};
  action_deg[axis] = params.tilt_deg;
  TrainObservation last = start.observation;
  for (int i = 0; i < steps; ++i) {
    const TrainStepResult result = env.step(action_deg);
    last = result.observation;
    if (result.terminated || result.truncated) {
      break;
    }
  }
  const std::array<double, 2> moved_mm = {last.x_mm - start.observation.x_mm, last.y_mm - start.observation.y_mm};
  return {moved_mm[axis], moved_mm[1 - axis]};
}

void check_axis(TestContext& t, const Movement& moved, double min_move_mm, const std::string& axis_name) {
  // ASSUMPTION: D-T7 says only "ball moves towards the positive axis". It counts when the ball moved at least
  // min_move_mm towards +axis and less sideways than that, so swapped x and y axes fail as well.
  t.check("+tilt_" + axis_name + " moves the ball towards +" + axis_name,
          moved.towards_mm >= min_move_mm && std::abs(moved.sideways_mm) < moved.towards_mm,
          number_text("%+.1f", moved.towards_mm) + " mm towards +" + axis_name + ", " +
              number_text("%+.1f", moved.sideways_mm) + " mm sideways, at least " + number_text("%g", min_move_mm) +
              " mm needed");
}

void d_t7(TestContext& t) {
  const Params params = required(kParamsCheck, [&] { return params_from(t.load_json("params.json")); });
  const MazeGrid maze = load_maze(t, params.maze_file);
  TrainEnv env(load_config(), {});  // reset always gets the maze, so there is no mazes folder

  const double max_tilt_deg = env.config().max_tilt_deg;
  if (!t.check("tilt_deg is positive and within max_tilt_deg",
               params.tilt_deg > 0.0 && params.tilt_deg <= max_tilt_deg,
               number_text("%g", params.tilt_deg) + " deg, max_tilt_deg " + number_text("%g", max_tilt_deg) +
                   "; maze " + maze.maze_id() + ", seed " + std::to_string(params.seed) + ", randomize " +
                   (params.randomize ? "true" : "false"))) {
    return;
  }
  for (std::size_t axis = 0; axis < kAxisNames.size(); ++axis) {
    try {
      check_axis(t, roll(env, maze, params, axis), params.min_move_mm, kAxisNames[axis]);
    } catch (const std::invalid_argument& error) {
      throw refused_maze(maze, error);
    }
  }
}

}  // namespace

void run_d_t7(TestContext& t) { run_with_inputs(t, d_t7); }

}  // namespace ondos::auto_controller::test_runner
