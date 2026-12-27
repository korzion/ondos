// EpisodeStepper: one TrainEnv episode under the rules of the runtime (D.5), one command at a time. play_episode plays
// whole episodes with it; PPO, which stops in the middle of an episode to learn, uses it directly.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "ondos/auto_controller/target_tilt.h"
#include "ondos/auto_controller/train_env.h"
#include "ondos/board_point.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

// What a controller gets for one command: the ball and the plate as on the bus, and a route with at least one point.
struct ControllerInput {
  msg::VisionBall ball;  // x_mm, y_mm, vx_mm_s, vy_mm_s
  msg::PlatformState platform;  // tilt_x_deg, tilt_y_deg
  std::vector<BoardPoint> target_points_mm;
  TargetTiltDeg previous_command;  // level when the controller starts again
  std::optional<double> dt_s;  // time since the last input; empty when the controller starts again
};

using EpisodeStep = std::function<TrainStepResult(const std::array<double, 2>& action_deg)>;  // TrainEnv::step

// What happened from a command until the controller's next input, or until the episode ended.
struct CommandResult {
  double reward = 0.0;
  std::size_t wall_hits = 0;
  double time_s = 0.0;  // simulated time since the reset
  bool reached_exit = false;
  bool is_out_of_time = false;

  [[nodiscard]] bool is_over() const { return reached_exit || is_out_of_time; }
};

// Starts an episode with random physics on this maze. Measurement noise can put the ball of the first frame outside the
// grid when it starts next to the outer wall (about 7 of a million episodes on the demo maze). Such an episode has no
// route to begin with, so another one is started; the same seed still gives the same episode. Throws
// std::invalid_argument when the maze never gives a route.
[[nodiscard]] TrainResetResult start_episode(TrainEnv& env, const MazeGrid& maze, std::optional<std::uint64_t> seed);

class EpisodeStepper {
 public:
  // Throws std::invalid_argument for a reset without a route.
  EpisodeStepper(const TrainResetResult& reset, EpisodeStep step);

  // The input for the next command. After the episode: the last input there was.
  [[nodiscard]] const ControllerInput& input() const { return input_; }

  // Applies the command until the next frame with a route, or until the episode is over.
  CommandResult apply(const TargetTiltDeg& command);

 private:
  EpisodeStep step_;
  ControllerInput input_;
};

}  // namespace ondos::auto_controller
