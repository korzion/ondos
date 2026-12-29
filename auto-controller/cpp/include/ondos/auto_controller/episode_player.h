// play_episode: one TrainEnv episode played by a controller under the rules of the runtime (D.5). The Evaluator uses it
// for the AI and the PID Controller, so both play under the same conditions.
#pragma once

#include <cstddef>
#include <functional>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/episode_stepper.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/target_tilt.h"
#include "ondos/auto_controller/train_env.h"

namespace ondos::auto_controller {

using EpisodeController = std::function<TargetTiltDeg(const ControllerInput&)>;

// The model as at runtime: its observation, its action and the scaling to degrees. The AIController must outlive the
// result. Throws NoModelError without a loaded model.
[[nodiscard]] EpisodeController episode_controller(const AIController& controller, double max_tilt_deg);
// The PID Controller; its integral starts from zero whenever the controller starts again. A copy is played.
[[nodiscard]] EpisodeController episode_controller(PIDController controller);
// The commands of this controller with RestingBallPush, as AutoControllerApp sends those of the AI Controller.
[[nodiscard]] EpisodeController with_resting_ball_push(EpisodeController controller, double max_tilt_deg);

struct EpisodeSummary {
  bool reached_exit = false;
  double time_s = 0.0;  // simulated time from the reset to the end of the episode
  std::size_t wall_hits = 0;
  double tilt_change_deg = 0.0;  // mean absolute change between successive commands, over both axes
};

// Plays the episode that starts with reset until step ends it. Throws std::invalid_argument for a reset without a
// route.
EpisodeSummary play_episode(const TrainResetResult& reset, const EpisodeStep& step,
                            const EpisodeController& controller);

}  // namespace ondos::auto_controller
