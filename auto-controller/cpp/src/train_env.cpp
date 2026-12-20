#include "ondos/auto_controller/train_env.h"

#include <algorithm>
#include <cmath>
#include <random>
#include <stdexcept>
#include <string>
#include <utility>

namespace ondos::auto_controller {
namespace {

constexpr double kMsPerS = 1000.0;
constexpr double kFirstFrameDtS = 0.0;  // the frame at reset has no previous frame
constexpr int kFramesInADrop = 2;  // a dropped camera frame makes the step last two frame periods

// Whole physics steps in a period; ties go to the even number, as Python's round().
int physics_steps_in(double period_s) {
  return static_cast<int>(std::nearbyint(period_s * kPhysicsHz));
}

std::uint64_t random_seed() {
  std::random_device device;
  return (static_cast<std::uint64_t>(device()) << 32) ^ static_cast<std::uint64_t>(device());
}

double norm(double x, double y) { return std::sqrt(x * x + y * y); }

}  // namespace

TrainEnv::TrainEnv(TrainEnvConfig config, std::filesystem::path mazes_dir)
    : config_(std::move(config)), mazes_dir_(std::move(mazes_dir)), vision_(config_) {}

// ------------------------------------------------------------------ IF-08

TrainResetResult TrainEnv::reset(std::optional<std::uint64_t> seed, const TrainResetOptions& options) {
  check_open();
  if (seed) {
    random_.emplace(*seed);
  } else if (!random_) {
    random_.emplace(random_seed());
  }
  has_episode_ = false;
  maze_ = checked_maze(options.maze);
  steps_to_exit_ = build_distance_map(*maze_);  // once per maze; plan_route reads it every step
  params_ = episode_params(options.randomize);
  world_.build(*maze_, config_, params_);
  const BoardPoint start_mm = start_position_mm();
  world_.place_ball(start_mm.x_mm, start_mm.y_mm);
  actuator_.emplace(config_.max_tilt_speed_deg_s, params_.latency_ms / kMsPerS);
  substeps_ = physics_steps_in(params_.step_dt_s);
  time_s_ = 0.0;
  exit_frames_ = 0;
  previous_action_deg_ = {0.0, 0.0};
  vision_.reset(*maze_, world_.walls(), params_.noise_std_mm, *random_);
  see_ball(kFirstFrameDtS);
  route_ = plan();
  route_distance_mm_ = distance_along_route_mm();
  has_episode_ = true;

  Json env_params = to_json(config_);
  env_params.update(to_json(params_));  // the episode's values replace the config's ranges
  return {observation(), {*maze_, std::move(env_params), route_.target_points_mm}};
}

TrainStepResult TrainEnv::step(const std::array<double, 2>& action_deg) {
  check_open();
  if (!has_episode_) {
    throw std::runtime_error("call reset() before step()");
  }
  const std::array<double, 2> applied_deg = limited_action(action_deg);
  actuator_->command(time_s_, applied_deg);
  TrainStepResult result;
  const double frame_dt_s = run_frame_period(result.info.wall_hits);
  see_ball(frame_dt_s);
  exit_frames_ = is_on_exit() ? exit_frames_ + 1 : 0;  // consecutive frames on the exit, as GameManager (5.3)
  route_ = plan();
  const std::array<double, 2> tilt_change_deg = {applied_deg[0] - previous_action_deg_[0],
                                                 applied_deg[1] - previous_action_deg_[1]};
  const double progress_mm = take_progress_mm();
  result.reward = reward(progress_mm, frame_dt_s, result.info.wall_hits.size(), tilt_change_deg);
  previous_action_deg_ = applied_deg;
  result.terminated = exit_frames_ >= config_.exit_hold_frames;
  result.truncated = time_s_ >= config_.time_limit_s;
  result.observation = observation();
  result.info.frame_dt_s = frame_dt_s;
  result.info.time_s = time_s_;
  result.info.cell = maze_->cell_of(BoardPoint{ball_.x_mm, ball_.y_mm});
  result.info.distance_to_exit_cells = route_.distance_to_exit_cells;
  result.info.is_on_exit = is_on_exit();
  result.info.target_points_mm = route_.target_points_mm;
  return result;
}

void TrainEnv::close() {
  if (is_closed_) {
    return;
  }
  world_ = PlateWorld();  // frees the Bullet world of the last episode
  is_closed_ = true;
  has_episode_ = false;
}

void TrainEnv::check_open() const {
  if (is_closed_) {
    throw std::runtime_error("TrainEnv is closed");
  }
}

// ------------------------------------------------------------------ episode set-up

MazeGrid TrainEnv::checked_maze(const std::optional<MazeGrid>& maze) {
  MazeGrid checked = maze ? *maze : random_maze_file();
  if (!checked.validate()) {
    throw std::invalid_argument("maze " + checked.maze_id() + " is not valid");
  }
  if (!fits_on_plate(checked)) {
    throw std::invalid_argument("maze " + checked.maze_id() + " does not fit on the " +
                                std::to_string(config_.plate_width_mm) + " x " +
                                std::to_string(config_.plate_height_mm) + " mm plate");
  }
  return checked;
}

bool TrainEnv::fits_on_plate(const MazeGrid& maze) const {
  // The maze with its outer walls lies on the plate, which is centred on the board origin (IF-04).
  const double half_wall_mm = maze.wall_thickness_mm() / 2.0;
  const double width_mm = maze.cols() * maze.cell_size_mm();
  const double height_mm = maze.rows() * maze.cell_size_mm();
  const BoardPoint origin_mm = maze.origin_mm();
  const std::array<double, 2> x_edges_mm = {origin_mm.x_mm - half_wall_mm, origin_mm.x_mm + width_mm + half_wall_mm};
  const std::array<double, 2> y_edges_mm = {origin_mm.y_mm - half_wall_mm, origin_mm.y_mm + height_mm + half_wall_mm};
  const double half_width_mm = config_.plate_width_mm / 2.0;
  const double half_height_mm = config_.plate_height_mm / 2.0;
  return std::all_of(x_edges_mm.begin(), x_edges_mm.end(), [&](double x) { return std::abs(x) <= half_width_mm; }) &&
         std::all_of(y_edges_mm.begin(), y_edges_mm.end(), [&](double y) { return std::abs(y) <= half_height_mm; });
}

MazeGrid TrainEnv::random_maze_file() {
  std::vector<std::filesystem::path> paths;
  std::error_code error;
  for (std::filesystem::directory_iterator file(mazes_dir_, error), end; !error && file != end;
       file.increment(error)) {
    if (file->is_regular_file() && file->path().extension() == ".json") {
      paths.push_back(file->path());
    }
  }
  if (error) {
    throw std::runtime_error("cannot read the mazes folder " + mazes_dir_.string() + ": " + error.message());
  }
  if (paths.empty()) {
    throw std::runtime_error("no maze files in " + mazes_dir_.string());
  }
  // Sorted by name, so a seed picks the same file on every system.
  std::sort(paths.begin(), paths.end(), [](const std::filesystem::path& a, const std::filesystem::path& b) {
    return a.filename().generic_string() < b.filename().generic_string();
  });
  return MazeGrid::load(paths[random_->index(paths.size())]);
}

EpisodeParams TrainEnv::episode_params(bool randomize) {
  EpisodeParams params = randomize ? random_episode_params(config_, *random_, maze_->cell_size_mm())
                                   : nominal_episode_params(config_, maze_->cell_size_mm());
  // A frame period lasts a whole number of physics steps, so step_dt_s is rounded to that; the reset info then shows
  // the frame period that is really used (a step with a frame drop lasts two).
  params.step_dt_s = physics_steps_in(params.step_dt_s) / static_cast<double>(kPhysicsHz);
  return params;
}

BoardPoint TrainEnv::start_position_mm() {
  std::optional<Cell> cell = maze_->start_cell();
  if (!cell) {
    // A maze file may leave start_cell out; then any cell but the exit can be the start (IF-04).
    std::vector<Cell> cells;
    for (int row = 0; row < maze_->rows(); ++row) {
      for (int col = 0; col < maze_->cols(); ++col) {
        if (Cell{row, col} != maze_->exit_cell()) {
          cells.push_back({row, col});
        }
      }
    }
    cell = cells[random_->index(cells.size())];
  }
  const BoardPoint centre_mm = maze_->cell_centre_mm(*cell);
  return {centre_mm.x_mm + params_.start_offset_mm[0], centre_mm.y_mm + params_.start_offset_mm[1]};
}

// ------------------------------------------------------------------ one step

std::array<double, 2> TrainEnv::limited_action(const std::array<double, 2>& action_deg) const {
  // The target tilt after the limits, as the platform applies it.
  std::array<double, 2> limited{};
  for (std::size_t axis = 0; axis < action_deg.size(); ++axis) {
    if (!std::isfinite(action_deg[axis])) {
      throw std::invalid_argument("action must be two finite numbers (deg)");
    }
    limited[axis] = std::min(std::max(action_deg[axis], -config_.max_tilt_deg), config_.max_tilt_deg);
  }
  return limited;
}

double TrainEnv::run_frame_period(std::vector<TrainWallHit>& wall_hits) {
  const double physics_dt_s = 1.0 / kPhysicsHz;
  // ASSUMPTION (as in the Python TrainEnv): IF-08 asks for "occasional frame drops" without a rate. With
  // frame_drop_chance the camera drops a frame, so the AI gets its next observation, and acts again, two frame
  // periods later.
  const int frames = random_->unit() < config_.frame_drop_chance ? kFramesInADrop : 1;
  const int physics_steps = frames * substeps_;
  // ASSUMPTION (as in the Python TrainEnv): tilt_offset_deg (IF-08 table) is a fixed error between the tilt the
  // platform measures and the real plate, so the physics gets the offset and the observation does not.
  for (int i = 0; i < physics_steps; ++i) {
    time_s_ += physics_dt_s;
    actuator_->advance(time_s_, physics_dt_s);
    const std::array<double, 2>& tilt_deg = actuator_->tilt_deg();
    world_.set_tilt(tilt_deg[0] + params_.tilt_offset_deg[0], tilt_deg[1] + params_.tilt_offset_deg[1]);
    for (const WallContact& contact : world_.step()) {
      if (std::optional<TrainWallHit> hit = wall_hit(contact)) {
        wall_hits.push_back(*hit);
      }
    }
  }
  return physics_steps * physics_dt_s;
}

std::optional<TrainWallHit> TrainEnv::wall_hit(const WallContact& contact) const {
  // A contact counts as a hit only if the ball came fast enough, as in Vision (IF-04, vision/event).
  const std::array<double, 2> position_mm = world_.ball_position_mm();
  const WallSegment& wall = contact.wall;
  const double vx_mm_s = contact.velocity_before_mm_s[0];
  const double vy_mm_s = contact.velocity_before_mm_s[1];
  TrainWallHit hit;
  double speed_towards_wall_mm_s = 0.0;
  if (wall.is_along_x) {
    hit.wall_side = wall.centre_y_mm > position_mm[1] ? msg::WallSide::kN : msg::WallSide::kS;
    speed_towards_wall_mm_s = hit.wall_side == msg::WallSide::kN ? vy_mm_s : -vy_mm_s;
  } else {
    hit.wall_side = wall.centre_x_mm > position_mm[0] ? msg::WallSide::kE : msg::WallSide::kW;
    speed_towards_wall_mm_s = hit.wall_side == msg::WallSide::kE ? vx_mm_s : -vx_mm_s;
  }
  if (speed_towards_wall_mm_s < config_.wall_hit_min_speed_mm_s) {
    return std::nullopt;
  }
  hit.cell = maze_->cell_of(BoardPoint{position_mm[0], position_mm[1]});
  hit.impact_speed_mm_s = speed_towards_wall_mm_s;
  return hit;
}

void TrainEnv::see_ball(double frame_dt_s) {
  // The ball as Vision reports it in this frame (filtered estimate, IF-04 vision/ball).
  ball_ = vision_.see(world_.ball_position_mm(), time_s_, frame_dt_s);
}

bool TrainEnv::is_on_exit() const {
  // Same rule as Vision's is_on_exit (IF-04): measured centre within exit_radius_mm; false when the ball was not
  // detected in this frame (is_predicted or not visible).
  const std::optional<std::array<double, 2>>& measured_mm = vision_.measured_mm();
  if (!measured_mm) {
    return false;
  }
  const BoardPoint exit_mm = maze_->exit_mm();
  return norm((*measured_mm)[0] - exit_mm.x_mm, (*measured_mm)[1] - exit_mm.y_mm) <= maze_->exit_radius_mm();
}

// ------------------------------------------------------------------ route and reward

Route TrainEnv::plan() const {
  // The same route function and input as Vision's PathPlanner (C.5): the filtered ball position, and no route while
  // the ball is not visible. So the AI sees the same routes as in a game (IF-04).
  if (!ball_.is_visible) {
    return Route{};  // plan/route invalid: ball not visible (C.5)
  }
  return plan_route(*maze_, steps_to_exit_, BoardPoint{ball_.x_mm, ball_.y_mm});
}

std::optional<double> TrainEnv::distance_along_route_mm() const {
  // Distance from the ball to the exit along the route: to the first route point, then one cell size per remaining
  // step. Empty without a valid route.
  if (route_.status != RouteStatus::kValid || route_.target_points_mm.empty() || !route_.distance_to_exit_cells) {
    return std::nullopt;
  }
  const BoardPoint& first_point_mm = route_.target_points_mm.front();
  const int steps_after_first_point = std::max(*route_.distance_to_exit_cells - 1, 0);
  const double distance_to_first_point_mm =
      norm(first_point_mm.x_mm - ball_.x_mm, first_point_mm.y_mm - ball_.y_mm);
  return distance_to_first_point_mm + steps_after_first_point * maze_->cell_size_mm();
}

double TrainEnv::take_progress_mm() {
  // How much closer to the exit the ball came in this step; 0 without a valid route.
  const std::optional<double> distance_mm = distance_along_route_mm();
  const std::optional<double> previous_mm = route_distance_mm_;
  route_distance_mm_ = distance_mm;
  if (!distance_mm || !previous_mm) {
    return 0.0;
  }
  return *previous_mm - *distance_mm;
}

double TrainEnv::reward(double progress_mm, double frame_dt_s, std::size_t wall_hit_count,
                        const std::array<double, 2>& tilt_change_deg) const {
  // Progress along the route, minus time, wall hits and large changes in tilt (D.5). The tilt change is squared, so
  // large changes cost much more than small ones.
  const double tilt_change_deg2 = tilt_change_deg[0] * tilt_change_deg[0] + tilt_change_deg[1] * tilt_change_deg[1];
  return config_.progress_reward_per_mm * progress_mm - config_.time_penalty_per_s * frame_dt_s -
         config_.wall_hit_penalty * static_cast<double>(wall_hit_count) -
         config_.tilt_change_penalty_per_deg2 * tilt_change_deg2;
}

// ------------------------------------------------------------------ outputs

TrainObservation TrainEnv::observation() const {
  const std::array<double, 2>& tilt_deg = actuator_->tilt_deg();
  TrainObservation raw_state;
  raw_state.x_mm = ball_.x_mm;
  raw_state.y_mm = ball_.y_mm;
  raw_state.vx_mm_s = ball_.vx_mm_s;
  raw_state.vy_mm_s = ball_.vy_mm_s;
  raw_state.tilt_x_deg = tilt_deg[0];
  raw_state.tilt_y_deg = tilt_deg[1];
  // applied tilt is the target after the angle and speed limits (IF-02). The plate follows it exactly here (the
  // motor is modelled by the speed limit, IF-06), so it equals the measured tilt.
  raw_state.applied_tilt_x_deg = tilt_deg[0];
  raw_state.applied_tilt_y_deg = tilt_deg[1];
  raw_state.is_visible = ball_.is_visible;
  raw_state.is_predicted = ball_.is_predicted;
  return raw_state;
}

}  // namespace ondos::auto_controller
