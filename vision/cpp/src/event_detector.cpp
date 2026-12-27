#include "ondos/vision/event_detector.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string_view>
#include <utility>

#include "ondos/vision/target_point.h"

namespace ondos::vision {
namespace {

// A ball radius is half its diameter; a wall face lies half the wall thickness inside the cell border.
constexpr double kHalf = 0.5;
constexpr std::size_t kStepSamples = 2;  // measured centres kept: enough for the step between the last two frames
constexpr std::string_view kWallHitMarginMm = "wall_hit_margin_mm";
constexpr std::string_view kWallHitMinSpeedMmS = "wall_hit_min_speed_mm_s";

// IF-04: is_on_exit and wall hits use the measured centre, which a predicted or lost ball does not have.
bool is_measured(const BallState& state) {
  return state.is_visible && !state.is_predicted && state.meas_x_mm.has_value() && state.meas_y_mm.has_value();
}

// x * y as an exact sum hi + lo (an error-free product: fma gives the rounding error of x * y).
struct ExactProduct {
  double hi;
  double lo;
};

ExactProduct exact_product(double x, double y) {
  const double hi = x * y;
  return {hi, std::fma(x, y, -hi)};
}

// The length of (x, y), computed as Python's math.hypot computes it (CPython vector_norm): scaled squares summed
// without rounding errors, a square root and one correction step. std::hypot of the C library rounds differently on
// MSVC, so a ball exactly on the marker edge could be on the exit on one platform and not on the other; with these
// plain double operations and fma the result is the same everywhere and the same as Python's.
double python_hypot(double x, double y) {
  x = std::fabs(x);
  y = std::fabs(y);
  const double max = std::max(x, y);
  if (max == 0.0) {
    return 0.0;
  }
  int max_exponent = 0;
  std::frexp(max, &max_exponent);
  const double scale = std::ldexp(1.0, -max_exponent);  // the ball and the marker are far from the subnormal numbers
  double sum = 1.0;
  double low_terms = 0.0;
  double sum_errors = 0.0;
  for (const double value : {x * scale, y * scale}) {  // scaling by a power of 2 loses nothing
    const ExactProduct square = exact_product(value, value);
    const double new_sum = sum + square.hi;  // sum >= 1 > square.hi, so (sum - new_sum) + square.hi is exact
    sum_errors += (sum - new_sum) + square.hi;
    sum = new_sum;
    low_terms += square.lo;
  }
  double length = std::sqrt(sum - 1.0 + (low_terms + sum_errors));
  const ExactProduct square = exact_product(-length, length);
  const double new_sum = sum + square.hi;
  sum_errors += (sum - new_sum) + square.hi;
  low_terms += square.lo;
  const double rest = new_sum - 1.0 + (low_terms + sum_errors);
  length += rest / (2.0 * length);  // differential correction
  return length / scale;
}

// IF-04: the measured ball centre is within exit_radius_mm of the target.
bool is_on_exit(const BallState& state, const MazeGrid& maze, std::optional<Cell> target_cell) {
  const BoardPoint exit_mm = target_mm(maze, target_cell);
  const double distance_mm = python_hypot(*state.meas_x_mm - exit_mm.x_mm, *state.meas_y_mm - exit_mm.y_mm);
  return distance_mm <= maze.exit_radius_mm();
}

// The last measured centre moved on by the step between the last two, or empty without two centres.
std::optional<std::array<double, 2>> step_ahead_mm(const std::vector<std::array<double, 2>>& measured_mm) {
  if (measured_mm.size() < kStepSamples) {
    return std::nullopt;
  }
  const std::array<double, 2>& before_mm = measured_mm[measured_mm.size() - 2];
  const std::array<double, 2>& last_mm = measured_mm.back();
  return std::array<double, 2>{last_mm[0] + (last_mm[0] - before_mm[0]), last_mm[1] + (last_mm[1] - before_mm[1])};
}

}  // namespace

// One side of a cell: its vision/event name, its wall bit flag and the direction towards it.
struct EventDetector::Side {
  msg::WallSide name;
  std::uint8_t wall_flag;
  bool is_x_axis;  // E and W walls stand across x, N and S walls across y
  int sign;        // +1 for the +x or +y side
};

namespace {

using Side = EventDetector::Side;

// The order of the wall bits (IF-04): N, E, S, W.
const std::array<Side, 4>& wall_sides() {
  static const std::array<Side, 4> kWallSides = {{
      {msg::WallSide::kN, kWallNorth, false, 1},
      {msg::WallSide::kE, kWallEast, true, 1},
      {msg::WallSide::kS, kWallSouth, false, -1},
      {msg::WallSide::kW, kWallWest, true, -1},
  }};
  return kWallSides;
}

// Filtered speed towards the wall on this side; negative while the ball moves away from it.
// ASSUMPTION (#51): IF-04 names the unfiltered centre for the distance only; the speed is the filtered one.
double speed_towards_mm_s(const BallState& state, const Side& side) {
  const double speed_mm_s = side.is_x_axis ? state.vx_mm_s : state.vy_mm_s;
  return side.sign * speed_mm_s;
}

// Distance from a ball centre to the face of the wall on this side of the cell; negative beyond the face.
// ASSUMPTION (#51): only the walls of the ball's own cell are checked. A wall stands on the cell border, so its face
// lies half the wall thickness inside the cell.
double distance_to_face_mm(double x_mm, double y_mm, const MazeGrid& maze, Cell cell, const Side& side) {
  const BoardPoint centre_mm = maze.cell_centre_mm(cell);
  const double cell_centre_mm = side.is_x_axis ? centre_mm.x_mm : centre_mm.y_mm;
  const double ball_mm = side.is_x_axis ? x_mm : y_mm;
  const double face_mm = cell_centre_mm + side.sign * kHalf * (maze.cell_size_mm() - maze.wall_thickness_mm());
  return side.sign * (face_mm - ball_mm);
}

msg::VisionEvent wall_hit_event(const BallState& state, Cell cell, const Side& side, double impact_speed_mm_s) {
  msg::VisionEvent event;
  event.kind = msg::EventKind::kWallHit;
  event.cell = cell;
  event.x_mm = *state.meas_x_mm;
  event.y_mm = *state.meas_y_mm;
  event.wall_side = side.name;
  event.impact_speed_mm_s = impact_speed_mm_s;
  return event;
}

}  // namespace

EventDetector::EventDetector(const VisionVariables& variables) : variables_(variables) {}

EventDetection EventDetector::update(const BallState& state, const MazeGrid& maze,
                                     std::optional<Cell> target_cell) {
  Json maze_json = maze.to_json();
  if (maze_json != maze_json_) {
    maze_json_ = std::move(maze_json);
    start_maze();
  }
  if (!is_measured(state)) {
    return {};
  }
  EventDetection detection;
  detection.is_on_exit = is_on_exit(state, maze, target_cell);
  detection.wall_hits = wall_hits(state, maze);
  return detection;
}

void EventDetector::start_maze() {
  // Contacts and steps belong to the walls of one maze; a new maze starts without them.
  contacts_.clear();
  speed_before_mm_s_.clear();
  measured_mm_.clear();
}

std::vector<msg::VisionEvent> EventDetector::wall_hits(const BallState& state, const MazeGrid& maze) {
  step_ahead_mm_ = step_ahead_mm(measured_mm_);
  measured_mm_.push_back({*state.meas_x_mm, *state.meas_y_mm});
  if (measured_mm_.size() > kStepSamples) {
    measured_mm_.erase(measured_mm_.begin());
  }
  const std::optional<Cell> cell = maze.cell_of(BoardPoint{*state.meas_x_mm, *state.meas_y_mm});
  if (!cell) {
    return {};
  }
  std::vector<msg::VisionEvent> hits;
  for (const Side& side : wall_sides()) {
    if (const std::optional<WallContact> hit_contact = update_side(side, state, maze, *cell)) {
      hits.push_back(wall_hit_event(state, hit_contact->cell, side, hit_contact->peak_speed_mm_s));
    }
  }
  return hits;
}

std::optional<EventDetector::WallContact> EventDetector::update_side(const Side& side, const BallState& state,
                                                                     const MazeGrid& maze, Cell cell) {
  // Follow the contact with the wall on one side; the contact when this frame is its hit, else empty.
  const double speed_mm_s = speed_towards_mm_s(state, side);
  const auto before = speed_before_mm_s_.find(side.name);
  const double speed_before_mm_s = before != speed_before_mm_s_.end() ? before->second : speed_mm_s;
  speed_before_mm_s_[side.name] = speed_mm_s;
  const bool is_within_reach_now = is_within_reach(side, state, maze, cell);
  auto contact = contacts_.find(side.name);
  if (contact == contacts_.end()) {
    if (!is_within_reach_now) {
      return std::nullopt;
    }
    // the speed of the frame before the ball came within reach is part of the approach
    contact = contacts_.emplace(side.name, WallContact{cell, speed_before_mm_s}).first;
  }
  if (!follow_contact(contact->second, cell, is_within_reach_now, speed_mm_s)) {
    contacts_.erase(contact);
    return std::nullopt;
  }
  const bool is_hit_now = !contact->second.is_hit && is_hit(contact->second, speed_mm_s);
  contact->second.is_hit = contact->second.is_hit || is_hit_now;  // one event per contact (IF-04)
  const WallContact current = contact->second;
  if (!is_within_reach_now && speed_mm_s <= 0) {
    contacts_.erase(contact);  // out of reach and moving away: the contact is over
  }
  if (!is_hit_now) {
    return std::nullopt;
  }
  return current;
}

bool EventDetector::follow_contact(WallContact& contact, Cell cell, bool is_within_reach_now, double speed_mm_s) {
  // Update a contact with this frame; false when the contact is over.
  if (is_within_reach_now) {
    contact.cell = cell;  // a ball running along a wall reaches it in the next cell too
    contact.frames_out_of_reach = 0;
    contact.peak_speed_mm_s = std::max(contact.peak_speed_mm_s, speed_mm_s);
    return true;
  }
  // ASSUMPTION (#51): the filtered speed drops a frame or two after the bounce, when the ball can already be out of
  // reach again, even back in the cell it came from. A contact therefore lasts up to kMaxFramesOutOfReach frames out
  // of reach, while the ball does not move away, and the hit names the last cell within reach.
  contact.frames_out_of_reach += 1;
  return contact.frames_out_of_reach <= kMaxFramesOutOfReach;
}

bool EventDetector::is_within_reach(const Side& side, const BallState& state, const MazeGrid& maze, Cell cell) const {
  // IF-04: a wall on this side and the measured centre at most ball radius + margin from its face.
  if ((maze.walls(cell) & side.wall_flag) == 0) {
    return false;
  }
  const double reach_mm = kHalf * maze.ball_diameter_mm() + variables_.get(kWallHitMarginMm).get<double>();
  if (distance_to_face_mm(*state.meas_x_mm, *state.meas_y_mm, maze, cell, side) <= reach_mm) {
    return true;
  }
  // ASSUMPTION (#51): at 30 frames per second a fast ball can bounce between two frames, with no frame within reach.
  // It also counts as within reach when it would touch the wall now had it kept its step between the last two
  // measured centres.
  if (!step_ahead_mm_) {
    return false;
  }
  return distance_to_face_mm((*step_ahead_mm_)[0], (*step_ahead_mm_)[1], maze, cell, side) <=
         kHalf * maze.ball_diameter_mm();
}

bool EventDetector::is_hit(const WallContact& contact, double speed_mm_s) const {
  // IF-04: fast enough before the contact, then a sudden drop; a ball rolling slowly along a wall is no hit.
  const bool is_fast_enough = contact.peak_speed_mm_s >= variables_.get(kWallHitMinSpeedMmS).get<double>();
  return is_fast_enough && speed_mm_s <= kHitSpeedDropFraction * contact.peak_speed_mm_s;
}

}  // namespace ondos::vision
