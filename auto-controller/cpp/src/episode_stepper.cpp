#include "ondos/auto_controller/episode_stepper.h"

#include <stdexcept>
#include <utility>

namespace ondos::auto_controller {
namespace {

constexpr TargetTiltDeg kLevel{};
constexpr int kMaxStarts = 10;  // many more than bad luck needs: the maze has no way to its target

std::invalid_argument no_route(const MazeGrid& maze) {
  return std::invalid_argument("maze " + maze.maze_id() + " has no route from the start to the target");
}

ControllerInput controller_input(const TrainObservation& state, std::vector<BoardPoint> target_points_mm,
                                 const TargetTiltDeg& previous_command, std::optional<double> dt_s) {
  ControllerInput input;
  input.ball.x_mm = state.x_mm;
  input.ball.y_mm = state.y_mm;
  input.ball.vx_mm_s = state.vx_mm_s;
  input.ball.vy_mm_s = state.vy_mm_s;
  input.platform.tilt_x_deg = state.tilt_x_deg;
  input.platform.tilt_y_deg = state.tilt_y_deg;
  input.target_points_mm = std::move(target_points_mm);
  input.previous_command = previous_command;
  input.dt_s = dt_s;
  return input;
}

}  // namespace

TrainResetResult start_episode(TrainEnv& env, const MazeGrid& maze, std::optional<std::uint64_t> seed) {
  TrainResetOptions options;
  options.maze = maze;
  for (int start = 0; start < kMaxStarts; ++start) {
    TrainResetResult reset = env.reset(start == 0 ? seed : std::nullopt, options);
    if (!reset.info.target_points_mm.empty()) {
      return reset;
    }
  }
  throw no_route(maze);
}

EpisodeStepper::EpisodeStepper(const TrainResetResult& reset, EpisodeStep step)
    : step_(std::move(step)),
      input_(controller_input(reset.observation, reset.info.target_points_mm, kLevel, std::nullopt)) {
  if (reset.info.target_points_mm.empty()) {
    throw no_route(reset.info.maze);
  }
}

CommandResult EpisodeStepper::apply(const TargetTiltDeg& command) {
  CommandResult total;
  TrainStepResult result;
  const auto step = [&](const TargetTiltDeg& tilt) {
    result = step_({tilt.target_tilt_x_deg, tilt.target_tilt_y_deg});
    total.reward += result.reward;
    total.wall_hits += result.info.wall_hits.size();
    total.reached_exit = result.terminated;
    total.is_out_of_time = result.truncated && !result.terminated;
  };

  step(command);
  TargetTiltDeg previous_command = command;
  std::optional<double> dt_s = result.info.frame_dt_s;
  while (result.info.target_points_mm.empty() && !total.is_over()) {
    // ASSUMPTION (#67): without a route (ball not visible) the Auto Controller sends nothing and starts again; the
    // platform levels the plate after its command timeout. Here the plate is levelled at once.
    step(kLevel);
    previous_command = kLevel;
    dt_s.reset();
  }
  total.time_s = result.info.time_s;
  if (!result.info.target_points_mm.empty()) {
    input_ = controller_input(result.observation, std::move(result.info.target_points_mm), previous_command, dt_s);
  }
  return total;
}

}  // namespace ondos::auto_controller
