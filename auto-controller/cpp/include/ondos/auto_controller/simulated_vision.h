// SimulatedVision: the ball as Vision reports it in vision/ball, for TrainEnv (IF-08).
//
// Each camera frame the true ball position gets noise (noise_std_mm), or it is not measured at all during a short
// occlusion near a wall. The measurement then goes through Vision's own filter (shared BallFilter, C.5 BallTracker),
// so x_mm, y_mm, vx_mm_s, vy_mm_s, is_visible and is_predicted behave as at runtime (IF-08: "the same low-pass filter
// as Vision"). As agreed in #47, the noise is added before the filter and an occlusion only drops measurements; the
// filter decides is_predicted and is_visible.
#pragma once

#include <array>
#include <optional>
#include <vector>

#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/train_random.h"
#include "ondos/auto_controller/wall_segment.h"
#include "ondos/ball_filter.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

// Noisy, sometimes missing ball measurements and Vision's filter on them.
class SimulatedVision {
 public:
  // Throws std::invalid_argument unless 0 < occlusion_min_ms <= occlusion_max_ms.
  explicit SimulatedVision(const TrainEnvConfig& config);

  // New episode: forget the ball. random comes from reset(seed), so a seed repeats the episode; it must outlive the
  // episode.
  void reset(const MazeGrid& maze, const std::vector<WallSegment>& walls, double noise_std_mm, TrainRandom& random);

  // One camera frame taken at t_s, frame_dt_s after the previous one. The first frame of an episode (frame_dt_s = 0)
  // cannot start an occlusion, so the ball is always seen at the start. Needs reset().
  BallEstimate see(const std::array<double, 2>& true_position_mm, double t_s, double frame_dt_s);

  // Measured centre {x, y} of the last frame; empty when the ball was not detected in it.
  [[nodiscard]] const std::optional<std::array<double, 2>>& measured_mm() const { return measured_mm_; }

 private:
  // True during an occlusion; a new one may start in this frame.
  bool is_hidden(const std::array<double, 2>& true_position_mm, double t_s, double frame_dt_s);
  bool starts_occlusion(const std::array<double, 2>& true_position_mm, double t_s, double frame_dt_s);
  // Ball centre within occlusion distance of any wall's centre line.
  [[nodiscard]] bool is_near_wall(const std::array<double, 2>& position_mm) const;
  TrainRandom& checked_random() const;

  TrainEnvConfig config_;
  BallFilter filter_;
  TrainRandom* random_ = nullptr;
  double noise_std_mm_ = 0.0;
  std::vector<WallSegment> walls_;
  double half_wall_length_mm_ = 0.0;
  double occlusion_distance_mm_ = 0.0;
  double hidden_until_s_;
  std::optional<std::array<double, 2>> measured_mm_;
};

}  // namespace ondos::auto_controller
