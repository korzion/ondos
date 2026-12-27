// C-T4 Exit detection (C-R4): is_on_exit of EventDetector is true with the ball on the exit marker and false 5 mm
// outside it; the same with a selected target cell. Inputs: vision/fixtures/C-T4/README.md.
//
// Direct checks: the ball placed at given distances from the target centre in every direction, 5 mm outside it, rolled
// onto it and off again, and a predicted and a lost ball on it. Clips: the ball placed on and next to the exit marker,
// played through the whole of Vision (clip_run.h). The checks of the exit marker and the clips are those of
// vision/run_test.py; the Python Vision has no target selection.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>

#include "c_tests.h"
#include "camera_frames.h"
#include "clip_helpers.h"
#include "clip_run.h"
#include "input_fields.h"
#include "maze_layouts.h"
#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/event_detector.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_variables.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

using tests::field;
using tests::number;
using tests::whole_number;

constexpr double kFullTurnDeg = 360.0;
constexpr double kRollSpeedMmS = 50.0;  // the rolling ball moves slowly; the exit decision does not use the speed
constexpr double kHalf = 0.5;           // the maze centre is half the maze size from its origin corner
constexpr double kPi = 3.141592653589793;
constexpr double kDegToRad = kPi / 180.0;  // Python's math.radians and math.degrees
constexpr double kRadToDeg = 180.0 / kPi;
constexpr int kRoundDecimals = 3;  // a wrong distance of the roll check is printed with three decimals
constexpr std::size_t kNumberTextSize = 64;
constexpr double kSyntheticSpeedMmS = 200.0;  // how fast the synthetic ball moves from one placement to the next

std::string short_number(double value) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), "%g", value);
  return text;
}

// Python's repr of round(value, 3): the shortest text, with ".0" for a whole number.
std::string rounded_repr(double value) {
  char text[kNumberTextSize];
  std::snprintf(text, sizeof(text), "%.*f", kRoundDecimals, value);
  std::string result = text;
  while (result.back() == '0') {
    result.pop_back();
  }
  if (result.back() == '.') {
    result += '0';
  }
  return result == "-0.0" ? "0.0" : result;
}

std::string true_or_false(bool value) { return value ? "true" : "false"; }

// What the ball is placed on: the exit marker, or a selected target cell (its centre, C-R4).
struct Target {
  BoardPoint centre_mm;
  std::optional<Cell> cell;  // empty = the exit marker
};

struct Inputs {
  MazeGrid maze;
  std::vector<double> distances_mm;
  double outside_mm = 0.0;
  int directions = 0;
  double roll_step_mm = 0.0;
  std::optional<Cell> target_cell;
};

// ASSUMPTION (#56, as in vision/run_test.py): the design document does not say how the ball is moved. The test gives
// EventDetector the ball samples BallTracker would give, so the result depends only on the exit decision.
// A ball sample at this distance from the target centre, in this direction; it moves away from the centre, or towards
// it when is_rolling_in.
BallState ball_sample(BoardPoint centre_mm, double distance_mm, double angle_deg, bool is_visible = true,
                      bool is_predicted = false, bool is_rolling_in = false) {
  const double dx = std::cos(angle_deg * kDegToRad);
  const double dy = std::sin(angle_deg * kDegToRad);
  const double x_mm = centre_mm.x_mm + distance_mm * dx;
  const double y_mm = centre_mm.y_mm + distance_mm * dy;
  const double speed_mm_s = is_rolling_in ? -kRollSpeedMmS : kRollSpeedMmS;
  const bool is_measured = is_visible && !is_predicted;
  BallState ball;
  ball.x_mm = x_mm;
  ball.y_mm = y_mm;
  ball.vx_mm_s = speed_mm_s * dx;
  ball.vy_mm_s = speed_mm_s * dy;
  ball.is_visible = is_visible;
  ball.is_predicted = is_predicted;
  if (is_measured) {
    ball.meas_x_mm = x_mm;
    ball.meas_y_mm = y_mm;
  }
  return ball;
}

// is_on_exit of one sample, from a new EventDetector with the default variables of Vision.
bool is_on_exit(const MazeGrid& maze, const BallState& sample, std::optional<Cell> target_cell) {
  const VisionVariables variables;
  EventDetector detector(variables);
  return detector.update(sample, maze, target_cell).is_on_exit;
}

// The ball at this distance from the target centre, in every direction: true exactly when it is on the target.
void check_distance(TestContext& t, const MazeGrid& maze, const Target& target, double distance_mm,
                    const std::vector<double>& angles_deg, const std::string& label) {
  const bool expected = distance_mm <= maze.exit_radius_mm();
  std::size_t correct = 0;
  for (const double angle_deg : angles_deg) {
    const BallState ball = ball_sample(target.centre_mm, distance_mm, angle_deg);
    correct += is_on_exit(maze, ball, target.cell) == expected ? 1U : 0U;
  }
  t.check(label + " (" + short_number(distance_mm) + " mm from the centre): is_on_exit " + true_or_false(expected),
          correct == angles_deg.size(),
          std::to_string(correct) + " of " + std::to_string(angles_deg.size()) + " directions");
}

// Distances from the target centre on the way in: from outside_distance_mm exactly to 0, every step_mm.
std::vector<double> roll_in_distances_mm(double outside_distance_mm, double step_mm) {
  const auto steps_before_centre = static_cast<int>(std::ceil(outside_distance_mm / step_mm));
  std::vector<double> distances_mm;
  for (int i = 0; i < steps_before_centre; ++i) {
    distances_mm.push_back(outside_distance_mm - i * step_mm);
  }
  distances_mm.push_back(0.0);
  return distances_mm;
}

// Method of C-R4: the ball rolls from next to the target (on the side of the maze centre) onto it and back.
void check_roll(TestContext& t, const MazeGrid& maze, const Target& target, double outside_distance_mm, double step_mm,
                const std::string& target_name) {
  const Json fields = maze.to_json();  // MazeGrid has no getter for the origin corner
  const double centre_x_mm = fields.at("origin_x_mm").get<double>() + kHalf * maze.cols() * maze.cell_size_mm();
  const double centre_y_mm = fields.at("origin_y_mm").get<double>() + kHalf * maze.rows() * maze.cell_size_mm();
  const double angle_deg =
      std::atan2(centre_y_mm - target.centre_mm.y_mm, centre_x_mm - target.centre_mm.x_mm) * kRadToDeg;
  const std::vector<double> distances_in_mm = roll_in_distances_mm(outside_distance_mm, step_mm);
  struct Sample {
    double distance_mm;
    bool is_rolling_in;
  };
  std::vector<Sample> path;
  for (const double distance_mm : distances_in_mm) {
    path.push_back({distance_mm, true});  // rolling in, towards the target centre
  }
  for (std::size_t i = distances_in_mm.size() - 1; i-- > 0;) {
    path.push_back({distances_in_mm[i], false});  // rolling out again, away from it
  }
  std::vector<std::string> wrong;
  for (const Sample& sample : path) {
    const BallState ball =
        ball_sample(target.centre_mm, sample.distance_mm, angle_deg, true, false, sample.is_rolling_in);
    if (is_on_exit(maze, ball, target.cell) != (sample.distance_mm <= maze.exit_radius_mm())) {
      wrong.push_back(rounded_repr(sample.distance_mm));
    }
  }
  std::string detail = std::to_string(path.size()) + " samples every " + short_number(step_mm) + " mm, from " +
                       short_number(outside_distance_mm) + " mm";
  if (!wrong.empty()) {
    std::string list;
    for (const std::string& distance : wrong) {
      list += (list.empty() ? "" : ", ") + distance;
    }
    detail += ", wrong at [" + list + "] mm";
  }
  t.check("ball rolled onto the " + target_name + " and off again: is_on_exit true exactly while on the " + target_name,
          wrong.empty(), detail);
}

// The direct checks of one target. target_name is "marker" or "selected target".
void check_target(TestContext& t, const Inputs& inputs, const Target& target, const std::string& target_name) {
  const MazeGrid& maze = inputs.maze;
  std::vector<double> angles_deg;
  for (int i = 0; i < inputs.directions; ++i) {
    angles_deg.push_back(i * kFullTurnDeg / inputs.directions);
  }
  const std::string placed_label = target.cell ? "selected target, ball placed" : "ball placed";
  for (const double distance_mm : inputs.distances_mm) {
    check_distance(t, maze, target, distance_mm, angles_deg, placed_label);
  }
  const double outside_distance_mm = maze.exit_radius_mm() + inputs.outside_mm;
  check_distance(t, maze, target, outside_distance_mm, angles_deg,
                 "ball " + short_number(inputs.outside_mm) + " mm outside the " + target_name);
  check_roll(t, maze, target, outside_distance_mm, inputs.roll_step_mm, target_name);
  // IF-04: is_on_exit is false while the ball is predicted or not visible, even on the target
  t.check("predicted ball on the " + target_name + ": is_on_exit false",
          !is_on_exit(maze, ball_sample(target.centre_mm, 0.0, 0.0, true, true), target.cell));
  t.check("lost ball on the " + target_name + ": is_on_exit false",
          !is_on_exit(maze, ball_sample(target.centre_mm, 0.0, 0.0, false), target.cell));
}

// ------------------------------------------------------------ clips
// ASSUMPTION (#244, as in vision/run_test.py): a clip comes with its placements: for each one its name, its distance
// and direction from the marker centre, and the first and last frame in which the ball rests there. The test computes
// the expected is_on_exit from the distance and the marker radius it is given: exit_radius_mm of maze_file for the
// synthetic clip, exit_radius_mm of the placements file (the printed marker) for a recorded clip; never from the maze
// Vision publishes, which is part of what is tested.

struct Placement {
  std::string name;
  double distance_mm = 0.0;
  double direction_deg = 0.0;
  std::size_t first_frame = 0;
  std::size_t last_frame = 0;
};

struct SyntheticClip {
  double still_s = 0.0;
  double rest_s = 0.0;
  double noise_sigma = 0.0;
  unsigned int seed = 0;
};

struct Clip {
  std::string name;
  std::optional<SyntheticClip> synthetic;  // else a recorded clip:
  std::filesystem::path clip_dir;
  double exit_radius_mm = 0.0;
  std::vector<Placement> placements;  // without frames for a synthetic clip, until it is written
};

struct ClipInputs {
  std::vector<Clip> clips;
  int read_maze_after_frames = 0;
  double min_seen_fraction = 0.0;
};

// The placements of a clip; InputError when they cannot be used.
std::vector<Placement> read_placements(const Json& placements, bool needs_frames) {
  if (!placements.is_array() || placements.empty()) {
    throw tests::InputError("placements must be a list of at least one placement, got " +
                            tests::python_repr(placements));
  }
  std::vector<Placement> read;
  for (const Json& placement : placements) {
    if (!placement.is_object() || !placement.contains("name") || !placement.at("name").is_string()) {
      throw tests::InputError("each placement needs a name, got " + tests::python_repr(placement));
    }
    Placement placed;
    placed.name = placement.at("name").get<std::string>();
    placed.distance_mm = number(placement, "distance_mm", 0.0);
    placed.direction_deg = number(placement, "direction_deg");
    if (needs_frames) {
      const int first = whole_number(placement, "first_frame", 0);
      placed.first_frame = static_cast<std::size_t>(first);
      placed.last_frame = static_cast<std::size_t>(whole_number(placement, "last_frame", first));
    }
    read.push_back(placed);
  }
  return read;
}

// One clip of params.json, checked as vision/run_test.py checks it (_c_t4_read_clip).
Clip read_clip(const TestContext& t, const Json& clip) {
  std::vector<std::string> kinds;
  for (const char* kind : {"clip", "synthetic_clip"}) {
    if (clip.is_object() && clip.contains(kind)) {
      kinds.emplace_back(kind);
    }
  }
  if (kinds.size() != 1) {
    throw tests::InputError("a clip needs exactly one of clip, synthetic_clip, got " + tests::python_repr(clip));
  }
  if (kinds[0] == "synthetic_clip") {
    const Json& synthetic = clip.at("synthetic_clip");
    if (!synthetic.is_object()) {
      throw tests::InputError("synthetic_clip must be an object, got " + tests::python_repr(synthetic));
    }
    Clip read;
    SyntheticClip drawn;
    drawn.still_s = number(synthetic, "still_s", 0.0);
    drawn.rest_s = number(synthetic, "rest_s", 0.0);
    drawn.noise_sigma = number(synthetic, "noise_sigma", 0.0);
    drawn.seed = static_cast<unsigned int>(whole_number(synthetic, "seed", 0));
    read.placements = read_placements(synthetic.contains("placements") ? synthetic.at("placements") : Json(), false);
    read.name = "synthetic clip (seed " + std::to_string(drawn.seed) + ")";
    read.synthetic = drawn;
    return read;
  }
  if (!clip.at("clip").is_string() || !clip.contains("placements") || !clip.at("placements").is_string()) {
    throw tests::InputError("clip and placements must be folder and file names, got " + tests::python_repr(clip));
  }
  const std::string folder = clip.at("clip").get<std::string>();
  std::error_code error;
  if (!std::filesystem::is_directory(input_path(t, folder), error)) {
    throw tests::InputError("clip folder " + folder + " not found");
  }
  std::ifstream placements_file(input_path(t, clip.at("placements").get<std::string>()), std::ios::binary);
  if (!placements_file) {
    throw std::runtime_error(clip.at("placements").get<std::string>() + ": cannot be read");
  }
  const Json placed = Json::parse(placements_file);
  if (!placed.is_object()) {
    throw tests::InputError("a placements file must be an object with a list of placements");
  }
  Clip read;
  read.name = folder;
  read.clip_dir = input_path(t, folder);
  read.placements = read_placements(placed.contains("placements") ? placed.at("placements") : Json(), true);
  const std::size_t frame_count = clip_frame_count(read.clip_dir);
  const bool is_past_the_end = std::any_of(read.placements.begin(), read.placements.end(), [&](const Placement& at) {
    return at.last_frame >= frame_count;
  });
  if (is_past_the_end) {
    throw tests::InputError(folder + ": a placement ends past the last frame of the clip (" +
                            std::to_string(static_cast<int>(frame_count) - 1) + ")");
  }
  read.exit_radius_mm = number(placed, "exit_radius_mm", 0.0);
  return read;
}

// The clips of params.json and the fields that playing them needs (_c_t4_clip_inputs).
ClipInputs read_clip_inputs(const TestContext& t, const Json& params) {
  const Json& clips = params.at("clips");
  if (!clips.is_array()) {
    throw tests::InputError("clips must be a list, got " + tests::python_repr(clips));
  }
  ClipInputs inputs;
  for (const Json& clip : clips) {
    inputs.clips.push_back(read_clip(t, clip));
  }
  inputs.read_maze_after_frames = whole_number(params, "read_maze_after_frames", 0);
  inputs.min_seen_fraction = number(params, "min_seen_fraction", 0.0);
  if (inputs.min_seen_fraction > 1.0) {
    throw tests::InputError("min_seen_fraction must be a share from 0 to 1, got " +
                            tests::python_repr(params.at("min_seen_fraction")));
  }
  return inputs;
}

std::string clip_names(const ClipInputs& inputs) {
  std::string names;
  for (const Clip& clip : inputs.clips) {
    names += (names.empty() ? "" : ", ") + clip.name;
  }
  return "clips: " + names;
}

std::size_t frames_in(double duration_s, double fps_hz) {
  return static_cast<std::size_t>(std::nearbyint(duration_s * fps_hz));  // Python's round()
}

// Where the synthetic ball is in every frame: still in the start cell for still_s, then moving to each placement and
// resting there for rest_s. Sets the first and last frame of each placement.
std::vector<BoardPoint> synthetic_positions_mm(const MazeGrid& maze, const SyntheticClip& synthetic, double fps_hz,
                                               std::vector<Placement>& placements) {
  BoardPoint position_mm = maze.cell_centre_mm(maze.start_cell().value());
  std::vector<BoardPoint> positions_mm(frames_in(synthetic.still_s, fps_hz), position_mm);
  for (Placement& placement : placements) {
    const double angle_rad = placement.direction_deg * kDegToRad;
    const BoardPoint target_mm{maze.exit_mm().x_mm + placement.distance_mm * std::cos(angle_rad),
                               maze.exit_mm().y_mm + placement.distance_mm * std::sin(angle_rad)};
    const double dx_mm = target_mm.x_mm - position_mm.x_mm;
    const double dy_mm = target_mm.y_mm - position_mm.y_mm;
    const int steps = std::max(1, static_cast<int>(std::ceil(std::hypot(dx_mm, dy_mm) / kSyntheticSpeedMmS * fps_hz)));
    for (int step = 1; step <= steps; ++step) {
      positions_mm.push_back({position_mm.x_mm + dx_mm * step / steps, position_mm.y_mm + dy_mm * step / steps});
    }
    placement.first_frame = positions_mm.size();
    positions_mm.insert(positions_mm.end(), frames_in(synthetic.rest_s, fps_hz), target_mm);
    placement.last_frame = positions_mm.size() - 1;
    position_mm = target_mm;
  }
  return positions_mm;
}

// ASSUMPTION (#244, as in vision/run_test.py): until the clip is recorded with the camera, a synthetic clip: the plate
// of maze_file with its markers, the ball and camera noise. No hand places the ball. It is drawn where the camera sees
// it: its centre is half a diameter above the plate. Writes the clip folder and sets the frames of the placements.
void write_synthetic_clip(const MazeGrid& maze, const VisionConfig& config, const SyntheticClip& synthetic,
                          const std::filesystem::path& clip_dir, std::vector<Placement>& placements) {
  const cv::Mat plate = tests::camera_frame(maze, config);  // the frame without the ball; it is drawn on a copy
  const double camera_height_mm = BoardCalibrator(config).calibrate(plate).camera_height_mm;
  const double ball_radius_mm = kHalf * maze.ball_diameter_mm();
  const double seen_further_out = camera_height_mm / (camera_height_mm - ball_radius_mm);
  const double fps_hz = config.camera_fps_hz;
  const std::vector<BoardPoint> positions_mm = synthetic_positions_mm(maze, synthetic, fps_hz, placements);
  ClipWriter writer(clip_dir, fps_hz);
  for (std::size_t index = 0; index < positions_mm.size(); ++index) {
    cv::Mat frame = plate.clone();
    const BoardPoint seen_mm{positions_mm[index].x_mm * seen_further_out, positions_mm[index].y_mm * seen_further_out};
    frame.setTo(tests::bgr_of(tests::kBallHsv),
                tests::polygon_mask({tests::outline_mm(seen_mm, ball_radius_mm, ball_radius_mm)}, config));
    tests::Lighting light;
    light.noise_sigma = synthetic.noise_sigma;
    light.seed = synthetic.seed + static_cast<unsigned int>(index);
    writer.write(tests::apply_lighting(frame, light),
                 tests::kClipPlaybackStartS + static_cast<double>(index) / fps_hz);
  }
  writer.close();
}

// Nothing when is_on_exit is right in every frame of the placement where the ball is measured, and the ball is measured
// in at least min_seen_fraction of its frames; otherwise what went wrong.
std::optional<std::string> placement_problem(const Placement& placement, const std::vector<TimedMessage>& balls,
                                             bool expected, double min_seen_fraction) {
  std::size_t measured = 0;
  std::size_t wrong = 0;
  for (const TimedMessage& ball : balls) {
    if (ball.frame < placement.first_frame || ball.frame > placement.last_frame || !is_measured(ball.message)) {
      continue;
    }
    ++measured;
    wrong += ball.message.at("is_on_exit").get<bool>() != expected ? 1U : 0U;
  }
  const std::size_t frame_count = placement.last_frame + 1 - placement.first_frame;
  if (static_cast<double>(measured) < min_seen_fraction * static_cast<double>(frame_count)) {
    return placement.name + ": ball measured in " + std::to_string(measured) + " of " + std::to_string(frame_count) +
           " frames";
  }
  if (wrong > 0) {
    return placement.name + ": is_on_exit " + true_or_false(!expected) + " in " + std::to_string(wrong) + " of " +
           std::to_string(measured) + " frames";
  }
  return std::nullopt;
}

// The placements on the marker, or those outside it: is_on_exit of vision/ball in their frames.
void check_placements(TestContext& t, const Clip& clip, const std::vector<TimedMessage>& balls, bool is_on_marker,
                      double min_seen_fraction) {
  std::size_t placement_count = 0;
  std::string names;
  std::string problems;
  for (const Placement& placement : clip.placements) {
    if ((placement.distance_mm <= clip.exit_radius_mm) != is_on_marker) {
      continue;
    }
    ++placement_count;
    names += (names.empty() ? "" : ", ") + placement.name;
    if (const auto problem = placement_problem(placement, balls, is_on_marker, min_seen_fraction)) {
      problems += (problems.empty() ? "" : "; ") + *problem;
    }
  }
  if (placement_count == 0) {
    return;
  }
  t.check(clip.name + ": ball " + (is_on_marker ? "on" : "outside") + " the marker: is_on_exit " +
              true_or_false(is_on_marker),
          problems.empty(),
          problems.empty() ? std::to_string(placement_count) + " placements: " + names : problems);
}

// Method of C-T4 with the camera: the clip through Vision; is_on_exit of vision/ball at every placement.
void check_clip(TestContext& t, Clip clip, const ClipInputs& inputs, const MazeGrid& maze,
                const std::filesystem::path& work_dir) {
  ClipSetup setup;
  setup.maze_files_dir = game_maze_files_dir();
  setup.read_maze_after_frames = {inputs.read_maze_after_frames};
  if (clip.synthetic) {
    setup.config = synthetic_plate_vision_config();
    clip.clip_dir = work_dir;
    clip.exit_radius_mm = maze.exit_radius_mm();
    write_synthetic_clip(maze, setup.config, *clip.synthetic, clip.clip_dir, clip.placements);
  } else {
    setup.config = vision_config(t, nullptr);
  }
  const ClipPlayback playback = play_clip(clip.clip_dir, setup);
  if (playback.of(topics::kVisionMaze).empty()) {
    t.check(clip.name + ": Vision reads the maze", false, "Vision published no maze for the clip");
    return;
  }
  const std::vector<TimedMessage> balls = playback.of(topics::kVisionBall);
  for (const bool is_on_marker : {true, false}) {
    check_placements(t, clip, balls, is_on_marker, inputs.min_seen_fraction);
  }
}

// ------------------------------------------------------------ inputs of the direct checks

// The selected target of params.json, a cell of the maze that is not the exit cell; empty without the field.
std::optional<Cell> target_cell_from(const Json& params, const MazeGrid& maze) {
  if (!params.contains("target_cell")) {
    return std::nullopt;
  }
  const Json& value = params.at("target_cell");
  const Cell cell{whole_number(value, "row", 0), whole_number(value, "col", 0)};
  if (cell.row >= maze.rows() || cell.col >= maze.cols() || cell == maze.exit_cell()) {
    throw tests::InputError("target_cell must be a cell of the maze other than the exit cell, got " +
                            tests::python_repr(value));
  }
  return cell;
}

std::vector<double> distances_from(const Json& params) {
  const Json values = field(params, "distances_mm");  // a copy: gcc sees a dangling reference in field()
  if (!values.is_array()) {
    throw tests::InputError("distances_mm must be a list of distances, got " + tests::python_repr(values));
  }
  std::vector<double> distances_mm;
  for (std::size_t i = 0; i < values.size(); ++i) {
    distances_mm.push_back(number(Json{{"distances_mm", values.at(i)}}, "distances_mm", 0.0));
  }
  return distances_mm;
}

}  // namespace

void c_t4(TestContext& t) {
  const Json params = t.load_json("params.json");
  std::optional<MazeGrid> maze;
  try {
    maze = MazeGrid::load(input_path(t, field(params, "maze_file").get<std::string>()));
  } catch (const tests::MissingFieldError& error) {
    t.check(kInputsCheck, false, std::string("maze_file cannot be used: KeyError: ") + error.what());
    return;
  } catch (const std::exception& error) {
    t.check(kInputsCheck, false, std::string("maze_file cannot be used: ") + error.what());
    return;
  }
  // New guard: Python reads these fields without a check (a missing one stops it with a traceback).
  const std::optional<Inputs> inputs = [&]() -> std::optional<Inputs> {
    try {
      Inputs read{*maze, distances_from(params), number(params, "outside_mm", 0.0),
                  whole_number(params, "directions", 1), number(params, "roll_step_mm"),
                  target_cell_from(params, *maze)};
      if (read.roll_step_mm <= 0.0) {
        throw tests::InputError("roll_step_mm must be more than 0, got " +
                                tests::python_repr(params.at("roll_step_mm")));
      }
      return read;
    } catch (const std::exception& error) {
      t.check(kInputsCheck, false, input_problem(error));
      return std::nullopt;
    }
  }();
  if (!inputs) {
    return;
  }
  const BoardPoint exit_mm = maze->exit_mm();
  std::cout << "  maze " << maze->maze_id() << ": exit marker at (" << short_number(exit_mm.x_mm) << ", "
            << short_number(exit_mm.y_mm) << ") mm, radius " << short_number(maze->exit_radius_mm()) << " mm"
            << std::endl;
  check_target(t, *inputs, {exit_mm, std::nullopt}, "marker");
  if (inputs->target_cell) {
    const Cell cell = *inputs->target_cell;
    std::cout << "  selected target: cell (" << cell.row << ", " << cell.col << ")" << std::endl;
    check_target(t, *inputs, {maze->cell_centre_mm(cell), cell}, "selected target");
    t.check("ball on the exit marker with a selected target: is_on_exit false",
            !is_on_exit(*maze, ball_sample(exit_mm, 0.0, 0.0), cell));
  }
  if (!params.contains("clips")) {
    return;
  }
  const std::optional<ClipInputs> clip_inputs =
      checked_inputs(t, [&] { return read_clip_inputs(t, params); }, clip_names);
  if (!clip_inputs) {
    return;
  }
  const WorkFolder work("c_t4");
  int clip_number = 0;
  for (const Clip& clip : clip_inputs->clips) {
    check_clip(t, clip, *clip_inputs, *maze, work.path() / std::to_string(++clip_number));
  }
}

}  // namespace ondos::vision::requirement_tests
