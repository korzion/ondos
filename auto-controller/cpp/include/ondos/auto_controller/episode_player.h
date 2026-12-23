// play_episode: one TrainEnv episode played by a controller under the rules of the runtime (D.5). The Evaluator uses it
// for the AI and the PID Controller, so both play under the same conditions.
#pragma once

#include <array>
#include <cstddef>
#include <functional>
#include <optional>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/target_tilt.h"
#include "ondos/auto_controller/train_env.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"

namespace ondos::auto_controller {

// What a controller gets for one command: the ball and the plate as on the bus, and a route with at least one point.
struct ControllerInput {
  msg::VisionBall ball;  // x_mm, y_mm, vx_mm_s, vy_mm_s
  msg::PlatformState platform;  // tilt_x_deg, tilt_y_deg
  std::vector<BoardPoint> target_points_mm;
  TargetTiltDeg previous_command;  // level when the controller starts again
  std::optional<double> dt_s;  // time since the last input; empty when the controller starts again
};

using EpisodeController = std::function<TargetTiltDeg(const ControllerInput&)>;
using EpisodeStep = std::function<TrainStepResult(const std::array<double, 2>& action_deg)>;  // TrainEnv::step

// The AI Controller as at runtime: its observation, its action and the scaling to degrees. The AIController must
// outlive the result. Throws NoModelError without a loaded model.
[[nodiscard]] EpisodeController episode_controller(const AIController& controller, double max_tilt_deg);
// The PID Controller; its integral starts from zero whenever the controller starts again. A copy is played.
[[nodiscard]] EpisodeController episode_controller(PIDController controller);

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
