// EventDetector of C · Vision (design document C.5): decides is_on_exit in each frame and detects wall hits
// (IF-04 vision/ball, vision/event).
//
// Both use the measured (unfiltered) ball centre; a predicted or lost ball has none, so it is not on the exit and hits
// nothing. The exit is the exit marker of the maze (exit_x_mm, exit_y_mm), or the centre of the selected target cell
// (PORTING.md section 8), which the Python detector does not know; exit_radius_mm counts for both.
#pragma once

#include <array>
#include <map>
#include <optional>
#include <vector>

#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/vision_variables.h"

namespace ondos::vision {

// ASSUMPTION (#51): IF-04 asks for "a sudden drop of the speed towards that wall" without a number. A drop counts when
// the speed towards the wall falls to this share of the highest speed towards it since the ball came within reach.
constexpr double kHitSpeedDropFraction = 0.5;
// ASSUMPTION (#51): the filtered speed drops a frame or two after a bounce. A contact that is out of reach lasts at
// most this many frames, so a ball that leaves a wall and brakes later, away from any wall, is no hit.
constexpr int kMaxFramesOutOfReach = 2;

// What one ball sample gives: is_on_exit for vision/ball and the vision/event messages of the wall hits found in it.
struct EventDetection {
  bool is_on_exit = false;
  std::vector<msg::VisionEvent> wall_hits;
};

// Decides is_on_exit for every ball sample and reports each wall hit once per contact.
class EventDetector {
 public:
  // The control variables are read in every sample (wall_hit_margin_mm and wall_hit_min_speed_mm_s are live, C.7),
  // so variables must outlive the detector; VisionNode owns both.
  explicit EventDetector(const VisionVariables& variables);

  struct Side;  // one side of a cell (N, E, S, W), defined in event_detector.cpp

  // is_on_exit for this sample and the wall hits found in it. target_cell is the selected target; empty = the exit
  // marker. Contacts and steps belong to the walls of one maze: a
  // different maze than in the previous call starts without them.
  // ASSUMPTION: the Python EventDetector starts again for every new maze object, so also for a rescan that finds the
  // same maze. A C++ caller keeps its maze in one place, so a maze counts as new when its contents differ. A rescan
  // runs with the plate level and still (5.5), so no contact is in progress across one.
  EventDetection update(const BallState& state, const MazeGrid& maze,
                        std::optional<Cell> target_cell = std::nullopt);

 private:
  // The ball came within reach of the wall on one side: the last cell where it was within reach of it, the highest
  // speed towards it while within reach, the frames since it was last within reach, and whether it was a hit.
  struct WallContact {
    Cell cell;
    double peak_speed_mm_s = 0.0;
    int frames_out_of_reach = 0;
    bool is_hit = false;
  };

  void start_maze();
  std::vector<msg::VisionEvent> wall_hits(const BallState& state, const MazeGrid& maze);
  std::optional<WallContact> update_side(const Side& side, const BallState& state, const MazeGrid& maze, Cell cell);
  static bool follow_contact(WallContact& contact, Cell cell, bool is_within_reach, double speed_mm_s);
  [[nodiscard]] bool is_within_reach(const Side& side, const BallState& state, const MazeGrid& maze, Cell cell) const;
  [[nodiscard]] bool is_hit(const WallContact& contact, double speed_mm_s) const;

  const VisionVariables& variables_;
  std::optional<Json> maze_json_;  // the maze of the previous call, to see when it changes
  std::map<msg::WallSide, WallContact> contacts_;  // side -> contact, from within reach until it ends
  std::map<msg::WallSide, double> speed_before_mm_s_;  // side -> speed towards it in the previous frame
  std::vector<std::array<double, 2>> measured_mm_;  // the last measured centres {x, y}
  std::optional<std::array<double, 2>> step_ahead_mm_;  // where the ball would be had it kept its last step
};

}  // namespace ondos::vision
