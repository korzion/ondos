#include "ondos/auto_controller/simulated_vision.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace ondos::auto_controller {
namespace {

constexpr double kMsPerS = 1000.0;
constexpr double kNotHiddenS = -std::numeric_limits<double>::infinity();  // hidden-until time without an occlusion

}  // namespace

SimulatedVision::SimulatedVision(const TrainEnvConfig& config)
    : config_(config), filter_(config.filter_noise, config.lost_timeout_ms), hidden_until_s_(kNotHiddenS) {
  if (!(0.0 < config.occlusion_min_ms && config.occlusion_min_ms <= config.occlusion_max_ms)) {
    throw std::invalid_argument("occlusion_min_ms must be > 0 and not above occlusion_max_ms");
  }
}

void SimulatedVision::reset(const MazeGrid& maze, const std::vector<WallSegment>& walls, double noise_std_mm,
                            TrainRandom& random) {
  filter_.reset();
  random_ = &random;
  noise_std_mm_ = noise_std_mm;
  walls_ = walls;
  half_wall_length_mm_ = maze.cell_size_mm() / 2.0;  // a wall covers one cell edge (IF-04)
  // Ball centre to wall centre line when the gap between the ball and the wall face is occlusion_wall_gap_mm.
  occlusion_distance_mm_ =
      maze.ball_diameter_mm() / 2.0 + maze.wall_thickness_mm() / 2.0 + config_.occlusion_wall_gap_mm;
  hidden_until_s_ = kNotHiddenS;
  measured_mm_.reset();
}

BallEstimate SimulatedVision::see(const std::array<double, 2>& true_position_mm, double t_s, double frame_dt_s) {
  TrainRandom& random = checked_random();
  if (is_hidden(true_position_mm, t_s, frame_dt_s)) {
    measured_mm_.reset();
    return filter_.update(std::nullopt, t_s);
  }
  const double noise_x_mm = random.normal(0.0, noise_std_mm_);
  const double noise_y_mm = random.normal(0.0, noise_std_mm_);
  measured_mm_ = std::array<double, 2>{true_position_mm[0] + noise_x_mm, true_position_mm[1] + noise_y_mm};
  return filter_.update(BoardPoint{(*measured_mm_)[0], (*measured_mm_)[1]}, t_s);
}

bool SimulatedVision::is_hidden(const std::array<double, 2>& true_position_mm, double t_s, double frame_dt_s) {
  if (t_s < hidden_until_s_) {
    return true;
  }
  return starts_occlusion(true_position_mm, t_s, frame_dt_s);
}

bool SimulatedVision::starts_occlusion(const std::array<double, 2>& true_position_mm, double t_s,
                                       double frame_dt_s) {
  // ASSUMPTION (as in the Python SimulatedVision): IF-08 says only "randomly false for short occlusions near
  // walls". An occlusion starts at occlusion_rate_per_s while the ball is near a wall and lasts a uniform time
  // between occlusion_min_ms and occlusion_max_ms, so a short one is bridged (is_predicted) and a long one loses
  // the ball. The chance is drawn only near a wall.
  const double start_chance = config_.occlusion_rate_per_s * frame_dt_s;
  if (!is_near_wall(true_position_mm) || checked_random().unit() >= start_chance) {
    return false;
  }
  const double duration_ms = checked_random().uniform(config_.occlusion_min_ms, config_.occlusion_max_ms);
  hidden_until_s_ = t_s + duration_ms / kMsPerS;
  return true;
}

bool SimulatedVision::is_near_wall(const std::array<double, 2>& position_mm) const {
  for (const WallSegment& wall : walls_) {
    const double offset_x_mm = position_mm[0] - wall.centre_x_mm;
    const double offset_y_mm = position_mm[1] - wall.centre_y_mm;
    const double along_mm = wall.is_along_x ? offset_x_mm : offset_y_mm;
    const double across_mm = wall.is_along_x ? offset_y_mm : offset_x_mm;
    const double beyond_end_mm = std::max(std::abs(along_mm) - half_wall_length_mm_, 0.0);
    if (std::hypot(beyond_end_mm, across_mm) <= occlusion_distance_mm_) {
      return true;
    }
  }
  return false;
}

TrainRandom& SimulatedVision::checked_random() const {
  if (random_ == nullptr) {
    throw std::logic_error("SimulatedVision: call reset() first");
  }
  return *random_;
}

}  // namespace ondos::auto_controller
