// The 3D scene of TwinPanel (E.5; was ThreeTwinViewport in control-station/src/renderer/threeTwinViewport.ts): the
// plate with its walls and target marker, the ball and the AI's target points, tilted as the platform reports, seen
// through a camera the operator can turn.
//
// The scene is kept in the board frame (D4: +x right, +y far edge, +z up, mm). The plate turns about the board
// origin: tilt_y_deg about +x (the middle frame), then tilt_x_deg about +y (the plate).
// ASSUMPTION (as the TypeScript viewport): the document does not say which axis is which; here the middle frame tilts
// front-back (tilt_y_deg) and carries the plate, which tilts left-right (tilt_x_deg).
//
// ASSUMPTION (#332): the scene is projected on the CPU and drawn into an ImGui draw list, which the app's OpenGL 3
// backend renders. Own OpenGL drawing would need an OpenGL loader in vcpkg.json and a window in every test; this way
// the scene draws the same on both systems and its geometry is tested headless. The parts are flat-shaded and sorted
// back to front by their centres (each part is a convex box, disc or sphere), with no shadows; that is all the Twin
// has to show (E-R6). Without a depth buffer the order is not always right: an inner wall's end can be drawn over the
// outer wall it meets, and from some low, turned views a wall can be drawn over the ball. The TypeScript view
// (three.js) had a depth buffer for this.
#pragma once

#include <imgui.h>

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/maze_grid.h"

namespace ondos::control_station {

// How the ball is drawn. TwinPanel chooses it from vision/ball and the message age.
enum class BallLook { kNormal, kPredicted, kLost, kStale };

// What one drawn frame shows: the latest messages, already checked for age by TwinPanel, so the scene only draws.
// ASSUMPTION (as the TypeScript viewport): E.5 gives update(msg) without saying what msg is; here it is this.
struct TwinFrame {
  std::optional<BoardPoint> ball_mm;  // latest vision/ball x_mm, y_mm; empty before the first one or without a maze
  BallLook ball_look = BallLook::kStale;
  double tilt_x_deg = 0.0;  // platform/state; 0 before the first one
  double tilt_y_deg = 0.0;
  std::vector<BoardPoint> target_points_mm;  // ai/status; empty when it is older than 1 s
};

using Vec3 = std::array<double, 3>;

// A box of the maze in the plate frame: its centre and its full size along x, y and z.
struct TwinBox {
  Vec3 centre_mm{};
  Vec3 size_mm{};
  bool is_outer = false;  // an outer wall (black) or the plate; an inner wall is white
};

// The plate box and the walls of a maze, every wall once (an inner wall is flagged in both neighbouring cells, IF-04).
struct TwinMazeParts {
  TwinBox plate;
  std::vector<TwinBox> walls;
  BoardPoint target_mm;  // centre of the target marker on the plate
  double target_radius_mm = 0.0;
  double ball_radius_mm = 0.0;
  BoardPoint maze_centre_mm;
  double view_size_mm = 0.0;  // the camera keeps this much in view (plate and side labels)
  double view_turn_rad = 0.0;  // the side of the plate the camera starts at
  std::array<BoardPoint, 4> side_label_mm{};  // +x, -x, +y, -y, just outside the plate edges
};

// The parts of a maze, with the target marker on target_cell (the operator's choice) or else on the exit marker.
TwinMazeParts twin_maze_parts(const MazeGrid& maze, std::optional<Cell> target_cell);

// ASSUMPTION (as the TypeScript viewport): not in the document. The side of the plate the camera starts at: the one
// where the exit is far and the start cell near. Without a start cell the maze centre stands in for it.
double view_turn_rad(const MazeGrid& maze);

// A point of the plate frame in the board frame, with the plate tilted by tilt_x_deg and tilt_y_deg (D4).
Vec3 tilted_point(const Vec3& plate_point_mm, double tilt_x_deg, double tilt_y_deg);

// The camera: it looks at the maze centre from a side of the plate and above it; the operator turns it with the
// mouse (no panning, the plate always stays in the middle) and moves it nearer or farther with the wheel.
struct TwinCamera {
  BoardPoint target_mm;
  double turn_rad = 0.0;   // about the vertical axis; 0 = in front of the plate's -y side
  double polar_rad = 0.0;  // from straight above
  double distance_mm = 0.0;
  double min_distance_mm = 0.0;
  double max_distance_mm = 0.0;

  // The camera position in the board frame.
  [[nodiscard]] Vec3 position_mm() const;
};

// The camera at the start, and after "Reset view", for a view of view_size_mm around target_mm.
TwinCamera default_camera(BoardPoint target_mm, double view_size_mm, double turn_rad);

// The mouse turned the view by these angles: the polar angle stays between straight above and the lowest view.
void turn_camera(TwinCamera& camera, double turn_delta_rad, double polar_delta_rad);
// The wheel moved by wheel_steps (positive = nearer); the distance stays between its limits.
void zoom_camera(TwinCamera& camera, double wheel_steps);

// A point of the board frame on the screen: pixel position inside the view rectangle and distance along the view
// direction (larger = farther). Empty for a point behind the camera.
struct ScreenPoint {
  ImVec2 position;
  double depth_mm = 0.0;
};
std::optional<ScreenPoint> project(const TwinCamera& camera, const Vec3& point_mm, ImVec2 view_min, ImVec2 view_size);

// The scene: set_maze, update and set_stale are the E.5 methods of TwinPanel's view; draw() draws one frame.
class TwinScene {
 public:
  TwinScene();

  // Builds the plate, the walls and the target marker of a maze. The retained maze comes again each time the panel
  // opens; the operator's view is kept for the same maze_id.
  void set_maze(const MazeGrid& maze, std::optional<Cell> target_cell);
  // The frame to draw. While stale the view stays frozen; only the ball's look changes (IF-02, IF-04), and old AI
  // points (an empty list) are hidden even then (IF-06).
  void update(const TwinFrame& frame);
  void set_stale(bool is_stale);

  // Draws the scene into the rectangle of draw_list.
  void draw(ImDrawList& draw_list, ImVec2 view_min, ImVec2 view_size) const;

  void reset_view();
  [[nodiscard]] TwinCamera& camera() { return camera_; }
  [[nodiscard]] const TwinCamera& camera() const { return camera_; }

  // What is drawn now (after update): for the numbers of TwinPanel and for the tests.
  [[nodiscard]] const TwinFrame& shown() const { return shown_; }
  [[nodiscard]] const std::optional<TwinMazeParts>& maze() const { return maze_; }
  [[nodiscard]] bool is_stale() const { return is_stale_; }

 private:
  std::optional<TwinMazeParts> maze_;
  std::optional<std::string> maze_id_;  // of the maze on the plate; empty before the first one
  TwinFrame shown_;
  bool is_stale_ = false;
  TwinCamera camera_;
};

}  // namespace ondos::control_station
