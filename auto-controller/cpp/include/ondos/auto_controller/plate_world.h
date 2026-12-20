// PlateWorld: the plate, the walls and the ball inside TrainEnv, simulated with Bullet (IF-08).
//
// Only this class talks to the physics library (its header does not include Bullet), so another library can be used
// without changing TrainEnv (D.10, "Chosen physics library does not fit"). Bullet works in metres and kilograms;
// everything that leaves this class is in mm, mm/s and deg (D4).
//
// The plate stays fixed and gravity is turned instead: seen from the plate, a tilted plate is the same as tilted
// gravity. So the ball position is directly in the board frame, as Vision reports it (IF-04). What this leaves out
// are the small forces caused by the plate's own turning speed.
//
// Bullet keeps one global setting (gDbvtMargin), which build() sets as PyBullet does: several PlateWorlds in one
// process are fine, but not built at the same time from several threads.
//
// The world is set up as PyBullet sets up its own (the Python TrainEnv used PyBullet 3.2.7 = Bullet 3.26, whose
// rigid-body code for bodies without links is the same as in Bullet 3.25 from vcpkg), so the C++ and the Python
// physics give the same ball path (tests/golden/train_env/README.md).
#pragma once

#include <array>
#include <memory>
#include <utility>
#include <vector>

#include "ondos/auto_controller/episode_params.h"
#include "ondos/auto_controller/train_env_config.h"
#include "ondos/auto_controller/wall_segment.h"
#include "ondos/maze_grid.h"

namespace ondos::auto_controller {

constexpr int kPhysicsHz = 240;  // IF-08: the physics runs at 240 Hz inside each step

// Gravity (m/s²) seen from a plate turned by tilt_x_deg about +y and by -tilt_y_deg about +x (D4). tilt_x_deg > 0
// gives a +x component, so the ball rolls to +x; the same for y.
std::array<double, 3> gravity_in_plate_frame_m_s2(double tilt_x_deg, double tilt_y_deg);

// A wall the ball started to touch in a physics step, with the ball velocity {vx, vy} (mm/s) just before it.
struct WallContact {
  WallSegment wall;
  std::array<double, 2> velocity_before_mm_s{};
};

// The simulated plate with its maze walls and the ball.
class PlateWorld {
 public:
  PlateWorld();
  ~PlateWorld();
  PlateWorld(const PlateWorld&) = delete;
  PlateWorld& operator=(const PlateWorld&) = delete;
  PlateWorld(PlateWorld&&) noexcept;
  PlateWorld& operator=(PlateWorld&&) noexcept;

  // Create the plate, the walls of the maze and the ball for a new episode; the world of an earlier episode is
  // removed first.
  void build(const MazeGrid& maze, const TrainEnvConfig& config, const EpisodeParams& params);

  // Put the ball at rest on the plate at (x_mm, y_mm). Needs build().
  void place_ball(double x_mm, double y_mm);
  // Tilt the plate (D4 signs) by turning gravity. Before build() it does nothing: build() starts with a level plate.
  void set_tilt(double tilt_x_deg, double tilt_y_deg);
  // One physics step of 1/kPhysicsHz s. Returns the walls the ball started to touch in this step, each with the ball
  // velocity just before the contact, in the order the walls were built. Needs build().
  std::vector<WallContact> step();

  // Every wall of the maze once, as built by build().
  [[nodiscard]] const std::vector<WallSegment>& walls() const;
  // True ball centre {x, y} in the board frame, without noise. Needs build().
  [[nodiscard]] std::array<double, 2> ball_position_mm() const;
  // True ball velocity {vx, vy}. Needs build().
  [[nodiscard]] std::array<double, 2> ball_velocity_mm_s() const;

 private:
  struct Bullet;  // the Bullet objects, only in plate_world.cpp
  std::unique_ptr<Bullet> bullet_;
};

}  // namespace ondos::auto_controller
