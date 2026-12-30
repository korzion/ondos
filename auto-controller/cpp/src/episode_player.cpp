#include "ondos/auto_controller/episode_player.h"

#include <cmath>
#include <utility>

#include "ondos/auto_controller/action_scaling.h"
#include "ondos/auto_controller/resting_ball_push.h"

namespace ondos::auto_controller {
namespace {

constexpr double kAxisCount = 2.0;

double mean_abs_change_deg(const TargetTiltDeg& previous, const TargetTiltDeg& command) {
  return (std::abs(command.target_tilt_x_deg - previous.target_tilt_x_deg) +
          std::abs(command.target_tilt_y_deg - previous.target_tilt_y_deg)) /
         kAxisCount;
}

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

EpisodeController with_resting_ball_push(EpisodeController controller, double max_tilt_deg) {
  return [controller = std::move(controller), push = RestingBallPush(), time_s = 0.0,
          max_tilt_deg](const ControllerInput& input) mutable {
    if (!input.dt_s) {
      push.reset();
    }
    time_s += input.dt_s.value_or(0.0);
    return push.apply(controller(input), input.ball, input.target_points_mm, time_s, max_tilt_deg);
  };
}

EpisodeSummary play_episode(const TrainResetResult& reset, const EpisodeStep& step,
                            const EpisodeController& controller) {
  EpisodeStepper episode(reset, step);
  EpisodeSummary summary;
  double tilt_change_sum_deg = 0.0;
  std::size_t command_count = 0;
  CommandResult result;
  while (!result.is_over()) {
    const TargetTiltDeg command = controller(episode.input());
    // ASSUMPTION (#68): D.5 does not define tilt smoothness; it is the mean absolute change between successive
    // commands, lower is smoother. The first command, and the first one after frames without a route, is compared with
    // the level plate, as in AutoControllerApp.
    tilt_change_sum_deg += mean_abs_change_deg(episode.input().previous_command, command);
    ++command_count;
    result = episode.apply(command);
    summary.wall_hits += result.wall_hits;
  }
  summary.reached_exit = result.reached_exit;
  summary.time_s = result.time_s;
  summary.tilt_change_deg = tilt_change_sum_deg / static_cast<double>(command_count);
  return summary;
}

}  // namespace ondos::auto_controller
