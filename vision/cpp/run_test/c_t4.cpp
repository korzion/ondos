// C-T4 Exit detection (C-R4): is_on_exit of EventDetector is true with the ball on the exit marker and false 5 mm
// outside it. Inputs: vision/fixtures/C-T4/README.md.
//
// The direct checks of vision/run_test.py are here: the ball placed at given distances from the marker centre in every
// direction, 5 mm outside it, rolled onto it and off again, and a predicted and a lost ball on it.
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
#include "input_fields.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/event_detector.h"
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

struct Inputs {
  MazeGrid maze;
  std::vector<double> distances_mm;
  double outside_mm = 0.0;
  int directions = 0;
  double roll_step_mm = 0.0;
};

// ASSUMPTION (#56, as in vision/run_test.py): the design document does not say how the ball is moved. The test gives
// EventDetector the ball samples BallTracker would give, so the result depends only on the exit decision.
// A ball sample at this distance from the exit marker centre, in this direction; it moves away from the marker centre,
// or towards it when is_rolling_in.
BallState ball_sample(const MazeGrid& maze, double distance_mm, double angle_deg, bool is_visible = true,
                      bool is_predicted = false, bool is_rolling_in = false) {
  const double dx = std::cos(angle_deg * kDegToRad);
  const double dy = std::sin(angle_deg * kDegToRad);
  const BoardPoint exit_mm = maze.exit_mm();
  const double x_mm = exit_mm.x_mm + distance_mm * dx;
  const double y_mm = exit_mm.y_mm + distance_mm * dy;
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
bool is_on_exit(const MazeGrid& maze, const BallState& sample) {
  const VisionVariables variables;
  EventDetector detector(variables);
  return detector.update(sample, maze).is_on_exit;
}

// The ball at this distance from the marker centre, in every direction: true exactly when it is on the marker.
void check_distance(TestContext& t, const MazeGrid& maze, double distance_mm, const std::vector<double>& angles_deg,
                    const std::string& label) {
  const bool expected = distance_mm <= maze.exit_radius_mm();
  std::size_t correct = 0;
  for (const double angle_deg : angles_deg) {
    correct += is_on_exit(maze, ball_sample(maze, distance_mm, angle_deg)) == expected ? 1U : 0U;
  }
  t.check(label + " (" + short_number(distance_mm) + " mm from the centre): is_on_exit " + true_or_false(expected),
          correct == angles_deg.size(),
          std::to_string(correct) + " of " + std::to_string(angles_deg.size()) + " directions");
}

// Distances from the marker centre on the way in: from outside_distance_mm exactly to 0, every step_mm.
std::vector<double> roll_in_distances_mm(double outside_distance_mm, double step_mm) {
  const auto steps_before_centre = static_cast<int>(std::ceil(outside_distance_mm / step_mm));
  std::vector<double> distances_mm;
  for (int i = 0; i < steps_before_centre; ++i) {
    distances_mm.push_back(outside_distance_mm - i * step_mm);
  }
  distances_mm.push_back(0.0);
  return distances_mm;
}

// Method of C-R4: the ball rolls from next to the marker (on the side of the maze centre) onto it and back.
void check_roll(TestContext& t, const MazeGrid& maze, double outside_distance_mm, double step_mm) {
  const Json fields = maze.to_json();  // MazeGrid has no getter for the origin corner
  const double centre_x_mm = fields.at("origin_x_mm").get<double>() + kHalf * maze.cols() * maze.cell_size_mm();
  const double centre_y_mm = fields.at("origin_y_mm").get<double>() + kHalf * maze.rows() * maze.cell_size_mm();
  const BoardPoint exit_mm = maze.exit_mm();
  const double angle_deg = std::atan2(centre_y_mm - exit_mm.y_mm, centre_x_mm - exit_mm.x_mm) * kRadToDeg;
  const std::vector<double> distances_in_mm = roll_in_distances_mm(outside_distance_mm, step_mm);
  struct Sample {
    double distance_mm;
    bool is_rolling_in;
  };
  std::vector<Sample> path;
  for (const double distance_mm : distances_in_mm) {
    path.push_back({distance_mm, true});  // rolling in, towards the marker centre
  }
  for (std::size_t i = distances_in_mm.size() - 1; i-- > 0;) {
    path.push_back({distances_in_mm[i], false});  // rolling out again, away from it
  }
  std::vector<std::string> wrong;
  for (const Sample& sample : path) {
    const BallState ball = ball_sample(maze, sample.distance_mm, angle_deg, true, false, sample.is_rolling_in);
    if (is_on_exit(maze, ball) != (sample.distance_mm <= maze.exit_radius_mm())) {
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
  t.check("ball rolled onto the marker and off again: is_on_exit true exactly while on the marker", wrong.empty(),
          detail);
}

// The placements of a clip; InputError when they cannot be used.
void check_placements(const Json& placements, bool needs_frames) {
  if (!placements.is_array() || placements.empty()) {
    throw tests::InputError("placements must be a list of at least one placement, got " +
                            tests::python_repr(placements));
  }
  for (const Json& placement : placements) {
    if (!placement.is_object() || !placement.contains("name") || !placement.at("name").is_string()) {
      throw tests::InputError("each placement needs a name, got " + tests::python_repr(placement));
    }
    number(placement, "distance_mm", 0.0);
    number(placement, "direction_deg");
    if (needs_frames) {
      const int first = whole_number(placement, "first_frame", 0);
      whole_number(placement, "last_frame", first);
    }
  }
}

// One clip of params.json, checked as vision/run_test.py checks it (_c_t4_read_clip); gives its name. The frame count
// of a clip folder is not checked: the clip is not played here.
std::string clip_name(const TestContext& t, const Json& clip) {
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
    for (const char* name : {"still_s", "rest_s", "noise_sigma"}) {
      number(synthetic, name, 0.0);
    }
    const int seed = whole_number(synthetic, "seed", 0);
    check_placements(synthetic.contains("placements") ? synthetic.at("placements") : Json(), false);
    return "synthetic clip (seed " + std::to_string(seed) + ")";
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
  check_placements(placed.contains("placements") ? placed.at("placements") : Json(), true);
  number(placed, "exit_radius_mm", 0.0);
  return folder;
}

// The clips of params.json and the fields that playing them needs (_c_t4_clip_inputs); gives the clip names.
std::vector<std::string> clip_names(const TestContext& t, const Json& params) {
  const Json& clips = params.at("clips");
  if (!clips.is_array()) {
    throw tests::InputError("clips must be a list, got " + tests::python_repr(clips));
  }
  std::vector<std::string> names;
  for (const Json& clip : clips) {
    names.push_back(clip_name(t, clip));
  }
  whole_number(params, "read_maze_after_frames", 0);
  const double min_seen = number(params, "min_seen_fraction", 0.0);
  if (min_seen > 1.0) {
    throw tests::InputError("min_seen_fraction must be a share from 0 to 1, got " +
                            tests::python_repr(params.at("min_seen_fraction")));
  }
  return names;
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
                  whole_number(params, "directions", 1), number(params, "roll_step_mm")};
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
  std::vector<double> angles_deg;
  for (int i = 0; i < inputs->directions; ++i) {
    angles_deg.push_back(i * kFullTurnDeg / inputs->directions);
  }
  for (const double distance_mm : inputs->distances_mm) {
    check_distance(t, *maze, distance_mm, angles_deg, "ball placed");
  }
  const double outside_distance_mm = maze->exit_radius_mm() + inputs->outside_mm;
  const std::string outside_label = "ball " + short_number(inputs->outside_mm) + " mm outside the marker";
  check_distance(t, *maze, outside_distance_mm, angles_deg, outside_label);
  check_roll(t, *maze, outside_distance_mm, inputs->roll_step_mm);
  // IF-04: is_on_exit is false while the ball is predicted or not visible, even on the marker
  t.check("predicted ball on the marker: is_on_exit false",
          !is_on_exit(*maze, ball_sample(*maze, 0.0, 0.0, true, true)));
  t.check("lost ball on the marker: is_on_exit false", !is_on_exit(*maze, ball_sample(*maze, 0.0, 0.0, false)));
  if (!params.contains("clips")) {
    return;
  }
  // The clip fields are checked as in vision/run_test.py, so a broken clips entry fails here too.
  const std::optional<std::vector<std::string>> names = checked_inputs(
      t, [&] { return clip_names(t, params); },
      [](const std::vector<std::string>& read) {
        std::string text;
        for (const std::string& name : read) {
          text += (text.empty() ? "" : ", ") + name;
        }
        return "clips: " + text;
      });
  if (!names) {
    return;
  }
  // ASSUMPTION (#304): playing a clip through Vision needs the C++ VisionNode with the maze scan, which is not ported
  // yet. Until then vision/run_test.py C-T4 plays the clips (#309); this runner checks their inputs only.
  std::cout << "  clips: not played here yet; Vision does not run as C++ (#309), vision/run_test.py C-T4 plays them"
            << std::endl;
}

}  // namespace ondos::vision::requirement_tests
