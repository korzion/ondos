// TrainEnv: the training environment of Learning (IF-08).
//
//   reset(seed, options) -> observation, info
//   step(action)         -> observation, reward, terminated, truncated, info
//
// The physics is in PlateWorld (Bullet) and the ball as Vision sees it (noise, short occlusions near walls, Vision's
// filter) in SimulatedVision. The observation is the raw state of IF-08 with the bus names and units (D4);
// ObservationBuilder (D.5) turns it into the network input with the same code as at runtime. Used only for training
// and offline evaluation, never during a game. The Gymnasium interface for the Python trainer is the pybind11 module
// of #318, which wraps this class.
#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

#include "ondos/auto_controller/episode_params.h"
#include "ondos/auto_controller/plate_world.h"
#include "ondos/auto_controller/simulated_vision.h"
#include "ondos/auto_controller/tilt_actuator.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/ball_filter.h"
#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/planning.h"
#include "ondos/route.h"

namespace ondos::auto_controller {

// The raw state of IF-08 (step table), with the bus names. The Python TrainEnv gives the numbers as float32; the
// pybind11 module (#318) converts them.
struct TrainObservation {
  double x_mm = 0.0;
  double y_mm = 0.0;
  double vx_mm_s = 0.0;
  double vy_mm_s = 0.0;
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
  double applied_tilt_x_deg = 0.0;
  double applied_tilt_y_deg = 0.0;
  bool is_visible = false;
  bool is_predicted = false;
};

// A wall hit in a step, as Vision reports it in vision/event (IF-04).
struct TrainWallHit {
  std::optional<Cell> cell;  // empty when the ball is outside the grid
  msg::WallSide wall_side = msg::WallSide::kN;
  double impact_speed_mm_s = 0.0;
};

struct TrainStepInfo {
  // ASSUMPTION: not in the Python info; added for the Evaluator (#320, #322). How long this step lasted (two frame
  // periods with a dropped frame) and the simulated time since reset, so the Evaluator counts run time exactly.
  double frame_dt_s = 0.0;
  double time_s = 0.0;
  std::optional<Cell> cell;  // cell of the filtered ball position; empty outside the grid
  std::optional<int> distance_to_exit_cells;  // empty without a valid route
  bool is_on_exit = false;
  std::vector<TrainWallHit> wall_hits;
  std::vector<BoardPoint> target_points_mm;  // empty without a valid route
};

struct TrainResetInfo {
  MazeGrid maze;  // the test maze
  Json env_params;  // the config with this episode's values over it (IF-08)
  std::vector<BoardPoint> target_points_mm;
};

struct TrainStepResult {
  TrainObservation observation;
  double reward = 0.0;
  bool terminated = false;
  bool truncated = false;
  TrainStepInfo info;
};

struct TrainResetResult {
  TrainObservation observation;
  TrainResetInfo info;
};

// IF-08 reset options.
struct TrainResetOptions {
  std::optional<MazeGrid> maze;  // empty: a random maze file from the mazes folder
  bool randomize = true;  // false: the nominal values of the config
};

// Plate, maze and ball for training and offline evaluation (IF-08).
class TrainEnv {
 public:
  // mazes_dir holds the maze files (shared/mazes/) a reset without a maze draws from. Throws std::invalid_argument
  // for a config SimulatedVision refuses.
  TrainEnv(TrainEnvConfig config, std::filesystem::path mazes_dir);
  // Not copied or moved: SimulatedVision keeps a reference to this environment's random numbers.
  TrainEnv(const TrainEnv&) = delete;
  TrainEnv& operator=(const TrainEnv&) = delete;
  TrainEnv(TrainEnv&&) = delete;
  TrainEnv& operator=(TrainEnv&&) = delete;
  ~TrainEnv() = default;

  // Start an episode. A seed starts the random numbers again, so the same seed repeats the episode; without one the
  // numbers go on from the last episode (the first time from a random seed), as in Gymnasium. Throws
  // std::invalid_argument for a maze that is not valid or does not fit on the plate, std::runtime_error when the
  // mazes folder has no maze file or after close().
  TrainResetResult reset(std::optional<std::uint64_t> seed = std::nullopt, const TrainResetOptions& options = {});

  // Apply a target tilt (deg, as ai/target_tilt) until the next camera frame. While the ball is not visible the route
  // is invalid, as in plan/route: target_points_mm is empty and distance_to_exit_cells is empty. At runtime the
  // controller then sends nothing (D.5) and the platform's command timeout levels the plate, so the trainer's wrapper
  // (#67) decides the action for such a step. Throws std::invalid_argument when an action is not finite,
  // std::runtime_error before reset() or after close().
  TrainStepResult step(const std::array<double, 2>& action_deg);

  // Free the physics library; a second call does nothing.
  void close();

  [[nodiscard]] const TrainEnvConfig& config() const { return config_; }

 private:
  [[nodiscard]] MazeGrid checked_maze(const std::optional<MazeGrid>& maze);
  [[nodiscard]] bool fits_on_plate(const MazeGrid& maze) const;
  [[nodiscard]] MazeGrid random_maze_file();
  [[nodiscard]] EpisodeParams episode_params(bool randomize);
  [[nodiscard]] BoardPoint start_position_mm();
  [[nodiscard]] std::array<double, 2> limited_action(const std::array<double, 2>& action_deg) const;
  double run_frame_period(std::vector<TrainWallHit>& wall_hits);
  [[nodiscard]] std::optional<TrainWallHit> wall_hit(const WallContact& contact) const;
  void see_ball(double frame_dt_s);
  [[nodiscard]] bool is_on_exit() const;
  [[nodiscard]] Route plan() const;
  [[nodiscard]] std::optional<double> distance_along_route_mm() const;
  double take_progress_mm();
  [[nodiscard]] double reward(double progress_mm, double frame_dt_s, std::size_t wall_hit_count,
                              const std::array<double, 2>& tilt_change_deg) const;
  [[nodiscard]] TrainObservation observation() const;
  void check_open() const;

  TrainEnvConfig config_;
  std::filesystem::path mazes_dir_;
  PlateWorld world_;
  SimulatedVision vision_;
  std::optional<TrainRandom> random_;
  bool is_closed_ = false;
  bool has_episode_ = false;  // step() needs reset() first (Gymnasium API)

  std::optional<MazeGrid> maze_;
  DistanceMap steps_to_exit_;
  EpisodeParams params_;
  std::optional<TiltActuator> actuator_;
  int substeps_ = 0;
  double time_s_ = 0.0;
  int exit_frames_ = 0;
  std::array<double, 2> previous_action_deg_{};
  BallEstimate ball_;
  Route route_;
  std::optional<double> route_distance_mm_;
};

}  // namespace ondos::auto_controller
