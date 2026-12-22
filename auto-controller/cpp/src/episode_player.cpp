#include "ondos/auto_controller/episode_player.h"

#include <cmath>
#include <stdexcept>
#include <utility>

#include "ondos/auto_controller/action_scaling.h"

namespace ondos::auto_controller {
namespace {

constexpr TargetTiltDeg kLevel{};
constexpr double kAxisCount = 2.0;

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

double mean_abs_change_deg(const TargetTiltDeg& previous, const TargetTiltDeg& command) {
  return (std::abs(command.target_tilt_x_deg - previous.target_tilt_x_deg) +
          std::abs(command.target_tilt_y_deg - previous.target_tilt_y_deg)) /
         kAxisCount;
}

bool is_over(const TrainStepResult& result) { return result.terminated || result.truncated; }

}  // namespace

EpisodeController episode_controller(const AIController& controller, double max_tilt_deg) {
  const ObservationBuilder& builder = controller.observation_builder();
  // ASSUMPTION (#68): the AI plays with the default runtime settings (full tilt scale, no smoothing). With them the
  // OutputShaper does not change the command, so it is not called.
  return [&controller, &builder, max_tilt_deg](const ControllerInput& input) {
    const Observation observation =
        builder.build(input.ball, input.platform, input.previous_command, input.target_points_mm);
    return to_target_tilt_deg(controller.act(observation), max_tilt_deg, kFullTiltScalePct);
  };
}

EpisodeController episode_controller(PIDController controller) {
  return [controller](const ControllerInput& input) mutable {
    if (!input.dt_s) {
      controller.reset();
    }
    return controller.compute(input.ball, input.target_points_mm.front(), input.dt_s);
  };
}

EpisodeSummary play_episode(const TrainResetResult& reset, const EpisodeStep& step,
                            const EpisodeController& controller) {
  if (reset.info.target_points_mm.empty()) {
    throw std::invalid_argument("maze " + reset.info.maze.maze_id() + " has no route from the start to the target");
  }
  EpisodeSummary summary;
  double tilt_change_sum_deg = 0.0;
  std::size_t command_count = 0;
  TrainStepResult result;
  const auto apply = [&](const TargetTiltDeg& command) {
    result = step({command.target_tilt_x_deg, command.target_tilt_y_deg});
    summary.wall_hits += result.info.wall_hits.size();
  };

  ControllerInput input = controller_input(reset.observation, reset.info.target_points_mm, kLevel, std::nullopt);
  while (true) {
    const TargetTiltDeg command = controller(input);
    // ASSUMPTION (#68): D.5 does not define tilt smoothness; it is the mean absolute change between successive
    // commands, lower is smoother. The first command, and the first one after frames without a route, is compared with
    // the level plate, as in AutoControllerApp.
    tilt_change_sum_deg += mean_abs_change_deg(input.previous_command, command);
    ++command_count;
    apply(command);
    TargetTiltDeg previous_command = command;
    std::optional<double> dt_s = result.info.frame_dt_s;
    while (result.info.target_points_mm.empty() && !is_over(result)) {
      // ASSUMPTION (#67): without a route (ball not visible) the Auto Controller sends nothing and starts again; the
      // platform levels the plate after its command timeout. Here the plate is levelled at once.
      apply(kLevel);
      previous_command = kLevel;
      dt_s.reset();
    }
    if (is_over(result)) {
      break;
    }
    input = controller_input(result.observation, result.info.target_points_mm, previous_command, dt_s);
  }

  summary.reached_exit = result.terminated;
  summary.time_s = result.info.time_s;
  summary.tilt_change_deg = tilt_change_sum_deg / static_cast<double>(command_count);
  return summary;
}

}  // namespace ondos::auto_controller
