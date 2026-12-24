// C-T1 Position accuracy (C-R1): BoardCalibrator and BallTracker give the ball within 3 mm at 9 known positions of a
// printed sheet, at 20 Hz or more, with the plate flat and on a 10 degree wedge. Inputs, checks and assumptions:
// vision/fixtures/C-T1/README.md.
#include <algorithm>
#include <chrono>
#include <climits>
#include <cmath>
#include <cstddef>
#include <exception>
#include <filesystem>
#include <iostream>
#include <limits>
#include <opencv2/core.hpp>
#include <optional>
#include <random>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "c_t1_sheet.h"
#include "c_t1_simulation.h"
#include "c_tests.h"
#include "input_fields.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"
#include "ondos/vision/ball_state.h"
#include "ondos/vision/ball_tracker.h"
#include "ondos/vision/board_calibrator.h"
#include "ondos/vision/camera.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/frame_grabber.h"
#include "ondos/vision/vision_variables.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;

using tests::field;
using tests::is_number;
using tests::Placement;
using tests::python_repr;
using tests::Sheet;
using tests::SheetPosition;

constexpr std::size_t kMinPositions = 9;  // C-T1 names 9 known positions
constexpr std::size_t kFirstRun = 1;
constexpr std::size_t kMinRateSamples = 2;  // a rate needs a gap between two samples
constexpr double kNotSeen = std::numeric_limits<double>::infinity();  // the error of a position without a sample
constexpr std::chrono::milliseconds kClipEndCheckPeriod{50};

struct Inputs {
  double max_error_mm = 0.0;
  double min_rate_hz = 0.0;
  double ball_diameter_mm = 0.0;
  Json changed_variables;
  Json runs;
  Sheet sheet;
};

// The parts under test; one calibrator and one tracker serve all runs.
struct VisionParts {
  explicit VisionParts(const Inputs& inputs)
      : variables(vision_variables(inputs.changed_variables)),
        calibrator(inputs.sheet.marker_dictionary, inputs.sheet.marker_size_mm, inputs.sheet.markers,
                   cv::Size2d(inputs.sheet.page_width_mm, inputs.sheet.page_height_mm)),
        tracker(variables, calibrator) {
    tracker.set_ball_diameter_mm(inputs.ball_diameter_mm);
  }
  VisionParts(const VisionParts&) = delete;  // the tracker refers to the other two
  VisionParts& operator=(const VisionParts&) = delete;

  VisionVariables variables;
  BoardCalibrator calibrator;
  BallTracker tracker;
};

// One frame: the time the test took the sample, the markers seen and the ball.
struct Sample {
  double t_s = 0.0;
  int markers_found = 0;
  BallState ball;
};

struct CalibrationResult {
  bool is_ok = false;
  std::string detail;
};

struct PlayedClip {
  std::vector<Sample> samples;                   // one per frame, in order
  std::optional<CalibrationResult> calibration;  // only of the first run
};

struct RunClip {
  fs::path clip_dir;
  std::vector<Placement> placements;
};

struct PositionValue {
  std::string position;
  double value = 0.0;
};

// A folder for the simulated clips, deleted with them when the test ends.
class ClipsFolder {
 public:
  ClipsFolder() : path_(fs::temp_directory_path() / ("ondos_c_t1_" + std::to_string(std::random_device{}()))) {
    fs::create_directories(path_);
  }
  ~ClipsFolder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  ClipsFolder(const ClipsFolder&) = delete;
  ClipsFolder& operator=(const ClipsFolder&) = delete;

  [[nodiscard]] fs::path run_dir(std::size_t number) const { return path_ / ("run_" + std::to_string(number)); }

 private:
  fs::path path_;
};

// The texts below are those of run_test.py, so both runners print the same lines.

std::string joined(const std::vector<std::string>& texts) {
  std::string result;
  for (const std::string& text : texts) {
    result += (result.empty() ? "" : ", ") + text;
  }
  return result;
}

// The error in one line, so a long message stays readable, with the name of the Python exception where Python has the
// same text. Other errors (broken JSON, a file that cannot be written) give C++'s own text.
std::string error_text(const std::exception& error) {
  std::string text;
  if (dynamic_cast<const tests::MissingFieldError*>(&error) != nullptr) {
    text = "KeyError:";
  } else if (dynamic_cast<const tests::InputError*>(&error) != nullptr) {
    text = "InputError:";
  } else if (dynamic_cast<const std::invalid_argument*>(&error) != nullptr) {
    text = "ValueError:";
  }
  std::istringstream words(error.what());
  for (std::string word; words >> word;) {
    text += (text.empty() ? "" : " ") + word;
  }
  return text;
}

// ---- inputs

double positive_number(const Json& params, const std::string& name) {
  const Json& value = field(params, name);
  if (!is_number(value) || value.get<double>() <= 0.0) {
    throw std::invalid_argument(name + " must be a number above 0, got " + python_repr(value));
  }
  return value.get<double>();
}

// The positions are the expected values of the test: each name once, and all that C-T1 asks for.
void check_positions(const std::vector<SheetPosition>& positions) {
  std::set<std::string> names;
  for (const SheetPosition& position : positions) {
    if (!names.insert(position.name).second) {
      throw std::invalid_argument("position name " + python_repr(Json(position.name)) +
                                  " is used twice in sheet.json");
    }
  }
  if (positions.size() < kMinPositions) {
    throw std::invalid_argument("C-T1 needs at least " + std::to_string(kMinPositions) +
                                " known positions, sheet.json has " + std::to_string(positions.size()));
  }
}

Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  if (!params.is_object()) {
    throw std::invalid_argument("params.json must be a JSON object");
  }
  Inputs inputs;
  inputs.max_error_mm = positive_number(params, "max_error_mm");
  inputs.min_rate_hz = positive_number(params, "min_rate_hz");
  inputs.ball_diameter_mm = positive_number(params, "ball_diameter_mm");
  inputs.changed_variables = field(params, "variables");
  if (!inputs.changed_variables.is_object()) {
    throw std::invalid_argument("variables must be a JSON object");
  }
  inputs.runs = field(params, "runs");
  if (!inputs.runs.is_array() || inputs.runs.empty()) {
    throw std::invalid_argument("runs must be a list with at least one run");
  }
  inputs.sheet = tests::load_sheet(t.path("sheet.json"));
  check_positions(inputs.sheet.positions);
  // The test gives the diameter with set_ball_diameter_mm, so a value in variables would be ignored.
  if (inputs.changed_variables.contains("ball_diameter_mm")) {
    throw std::invalid_argument("ball_diameter_mm is set by the field of that name, not in variables");
  }
  return inputs;
}

// ---- the clip of a run

const SheetPosition* find_position(const Sheet& sheet, const std::string& name) {
  const auto found = std::find_if(sheet.positions.begin(), sheet.positions.end(),
                                  [&name](const SheetPosition& position) { return position.name == name; });
  return found == sheet.positions.end() ? nullptr : &*found;
}

bool is_frame_number(const Json& value) { return value.is_number_integer() && value.get<double>() >= 0.0; }

// A frame number past the range of int is past the end of every clip, as INT_MAX is.
int frame_number(const Json& value) {
  return static_cast<int>(std::min(value.get<double>(), static_cast<double>(INT_MAX)));
}

Placement placement_from(const Json& placement, const Sheet& sheet) {
  if (!placement.is_object()) {
    throw std::invalid_argument("a placement must be a JSON object, got " + python_repr(placement));
  }
  const Json position = field(placement, "position");
  if (!position.is_string() || find_position(sheet, position.get<std::string>()) == nullptr) {
    throw std::invalid_argument("position " + python_repr(position) + " is not in sheet.json");
  }
  const std::string name = position.get<std::string>();
  const Json first_frame = field(placement, "first_frame");
  const Json last_frame = field(placement, "last_frame");
  if (!is_frame_number(first_frame) || !is_frame_number(last_frame)) {
    throw std::invalid_argument(name + ": first_frame and last_frame must be integers of 0 or more");
  }
  if (first_frame > last_frame) {
    throw std::invalid_argument(name + ": first_frame " + python_repr(first_frame) + " is after last_frame " +
                                python_repr(last_frame));
  }
  return {name, frame_number(first_frame), frame_number(last_frame)};
}

// Every known position must be there exactly once.
void check_coverage(const std::vector<Placement>& placements, const Sheet& sheet) {
  std::set<std::string> names;
  std::set<std::string> repeated;  // in the order of the names, as Python prints them
  for (const Placement& placement : placements) {
    if (!names.insert(placement.position).second) {
      repeated.insert(placement.position);
    }
  }
  std::vector<std::string> missing;
  for (const SheetPosition& position : sheet.positions) {
    if (names.count(position.name) == 0) {
      missing.push_back(position.name);
    }
  }
  if (!missing.empty() || !repeated.empty()) {
    throw std::invalid_argument(
        "a run needs one placement for every position; missing: " + (missing.empty() ? "none" : joined(missing)) +
        "; used more than once: " + (repeated.empty() ? "none" : joined({repeated.begin(), repeated.end()})));
  }
}

std::vector<Placement> placements_from(const Json& list, const Sheet& sheet) {
  if (!list.is_array() || list.empty()) {
    throw std::invalid_argument("placements must be a list with at least one placement");
  }
  std::vector<Placement> placements;
  for (const Json& placement : list) {
    placements.push_back(placement_from(placement, sheet));
  }
  check_coverage(placements, sheet);
  return placements;
}

RunClip recorded_clip(const TestContext& t, const Inputs& inputs, const Json& run) {
  std::vector<Placement> placements = placements_from(field(run, "placements"), inputs.sheet);
  const Json& clip = run.at("clip");
  if (!clip.is_string()) {
    throw std::invalid_argument("clip must be a folder name or path, got " + python_repr(clip));
  }
  return {input_path(t, clip.get<std::string>()), std::move(placements)};
}

RunClip simulated_clip(const Inputs& inputs, const Json& fields, const fs::path& clip_dir, bool is_first_run) {
  if (!fields.is_object()) {
    throw std::invalid_argument("simulation must be a JSON object");
  }
  const tests::Simulation simulation = tests::check_simulation(fields);
  if (is_first_run && (simulation.tilt_x_deg != 0.0 || simulation.tilt_y_deg != 0.0)) {
    throw std::invalid_argument("the first run must be the flat plate: calibrate_camera runs on its first frame");
  }
  ClipWriter writer(clip_dir, simulation.fps_hz);
  std::vector<Placement> placements =
      tests::simulate_clip(inputs.sheet, fields, inputs.ball_diameter_mm,
                           [&writer](const cv::Mat& frame, double t_s) { writer.write(frame, t_s); });
  writer.close();
  return {clip_dir, std::move(placements)};
}

// ASSUMPTION (#53): the design document does not say how a clip is given or how the known positions are told. A run is
// one clip folder and a list of placements (position name, first and last frame of the ball at rest). Until a clip is
// recorded on the real plate, a run is simulated: the clip is written to clip_dir and gives its own placements.
RunClip run_clip(const TestContext& t, const Inputs& inputs, const Json& run, const fs::path& clip_dir,
                 bool is_first_run) {
  if (!run.is_object()) {
    throw std::invalid_argument("a run must be a JSON object, got " + python_repr(run));
  }
  if (run.contains("simulation") == run.contains("clip")) {
    throw std::invalid_argument("a run needs exactly one of 'simulation' and 'clip'");
  }
  return run.contains("clip") ? recorded_clip(t, inputs, run)
                              : simulated_clip(inputs, run.at("simulation"), clip_dir, is_first_run);
}

// ---- playing a clip

CalibrationResult calibrate(BoardCalibrator& calibrator, const cv::Mat& frame) {
  try {
    const Calibration calibration = calibrator.calibrate(frame);
    return {true, "reprojection error " + number_text("%.2f", calibration.reprojection_error_mm) +
                      " mm, camera height " + number_text("%.0f", calibration.camera_height_mm) + " mm"};
  } catch (const NotCalibratedError& error) {
    return {false, error.what()};
  }
}

// Plays a clip in real time through the calibrator and the tracker; empty when it cannot be opened.
// ASSUMPTION (#53): calibrate_camera runs on the first frame of the first run, so the first run must be the flat plate.
// ASSUMPTION (#53): the test does not start VisionNode or a broker. It gives each frame to BoardCalibrator and
// BallTracker in the order of VisionNode, like the other C tests that need no other module.
std::optional<PlayedClip> play(VisionParts& vision, const fs::path& clip_dir, bool is_first_run) {
  PlayedClip played;
  EventLoop loop;
  FrameGrabber grabber(loop, CameraSettings{}, [&](const cv::Mat& frame, double t_arrival_s) {
    if (is_first_run && played.samples.empty()) {
      played.calibration = calibrate(vision.calibrator, frame);
    }
    vision.calibrator.update(frame);
    const BallState ball = vision.tracker.update(frame, t_arrival_s);
    played.samples.push_back({now_s(), vision.calibrator.markers_found(), ball});
  });
  if (!grabber.open_clip(clip_dir)) {
    return std::nullopt;
  }
  // Not in the frame handler: a clip without frames, or with a video shorter than its arrival times, ends without one.
  loop.call_every(kClipEndCheckPeriod, [&] {
    if (grabber.is_clip_finished()) {
      loop.stop();
    }
  });
  loop.run();
  return played;
}

// ---- what the samples say

std::vector<Sample> samples_of(const PlayedClip& played, const Placement& placement) {
  const auto count = static_cast<std::ptrdiff_t>(played.samples.size());
  const auto first = std::min<std::ptrdiff_t>(placement.first_frame, count);
  const auto last = std::min<std::ptrdiff_t>(placement.last_frame, count - 1);
  return {played.samples.begin() + first, played.samples.begin() + std::max(first, last + 1)};
}

// ASSUMPTION (#53): edit_state is not looked at. A hand that places the ball makes it hand_present, which C-T1 expects;
// only the frames in which the ball rests count, and in them only the samples that are visible and not predicted.
bool is_seen(const Sample& sample) { return sample.ball.is_visible && !sample.ball.is_predicted; }

// ASSUMPTION (#53): the position compared is the filtered x_mm, y_mm that Vision publishes on vision/ball; the error of
// a position is the largest error of its samples.
double largest_error_mm(const std::vector<Sample>& samples, const SheetPosition& expected) {
  double largest_mm = kNotSeen;
  for (const Sample& sample : samples) {
    if (is_seen(sample)) {
      const double error_mm = std::hypot(sample.ball.x_mm - expected.x_mm, sample.ball.y_mm - expected.y_mm);
      largest_mm = largest_mm == kNotSeen ? error_mm : std::max(largest_mm, error_mm);
    }
  }
  return largest_mm;
}

// ASSUMPTION (#53): the rate is measured from the moments the test takes the samples (the clip plays in real time): the
// samples seen, minus one, over the time from the first to the last frame of the placement. Lost frames count in the
// time, so they lower the rate, and so does processing that is slower than the frames.
double seen_rate_hz(const std::vector<Sample>& samples) {
  const auto seen_count = static_cast<std::size_t>(std::count_if(samples.begin(), samples.end(), is_seen));
  if (seen_count < kMinRateSamples) {
    return 0.0;
  }
  const double duration_s = samples.back().t_s - samples.front().t_s;
  return duration_s > 0.0 ? static_cast<double>(seen_count - 1) / duration_s : 0.0;
}

bool has_smaller_value(const PositionValue& left, const PositionValue& right) { return left.value < right.value; }

// Worst position first with the limit, then the other positions.
std::string error_detail(const std::vector<PositionValue>& errors_mm, double max_error_mm) {
  const PositionValue& worst = *std::max_element(errors_mm.begin(), errors_mm.end(), has_smaller_value);
  std::string detail = worst.value == kNotSeen
                           ? "not seen at " + worst.position
                           : "worst " + number_text("%.2f", worst.value) + " mm at " + worst.position;
  detail += " (at most " + number_text("%g", max_error_mm) + " mm)";
  std::vector<std::string> others;
  for (const PositionValue& error : errors_mm) {
    if (error.position != worst.position) {
      others.push_back(error.position + " " +
                       (error.value == kNotSeen ? "not seen" : number_text("%.2f", error.value)));
    }
  }
  return others.empty() ? detail : detail + "; " + joined(others);
}

// ---- the checks

void check_markers(TestContext& t, const std::string& run_name, const std::vector<std::vector<Sample>>& at_rest,
                   std::size_t marker_count) {
  std::size_t frame_count = 0;
  std::size_t complete_count = 0;
  for (const std::vector<Sample>& samples : at_rest) {
    frame_count += samples.size();
    complete_count += static_cast<std::size_t>(std::count_if(
        samples.begin(), samples.end(),
        [marker_count](const Sample& sample) { return sample.markers_found == static_cast<int>(marker_count); }));
  }
  t.check(run_name + ": the " + std::to_string(marker_count) + " markers are seen while the ball rests",
          frame_count > 0 && complete_count == frame_count,
          std::to_string(complete_count) + " of " + std::to_string(frame_count) + " frames");
}

void check_error(TestContext& t, const std::string& run_name, const std::vector<PositionValue>& errors_mm,
                 double max_error_mm) {
  const bool is_ok = std::all_of(errors_mm.begin(), errors_mm.end(), [max_error_mm](const PositionValue& error) {
    return error.value <= max_error_mm;
  });
  t.check(run_name + ": position error at the " + std::to_string(errors_mm.size()) + " positions", is_ok,
          error_detail(errors_mm, max_error_mm));
}

void check_rate(TestContext& t, const std::string& run_name, const std::vector<PositionValue>& rates_hz,
                double min_rate_hz) {
  const PositionValue& lowest = *std::min_element(rates_hz.begin(), rates_hz.end(), has_smaller_value);
  t.check(run_name + ": ball samples per second", lowest.value >= min_rate_hz,
          "lowest " + number_text("%.1f", lowest.value) + " Hz at " + lowest.position + " (at least " +
              number_text("%g", min_rate_hz) + " Hz)");
}

void check_played_clip(TestContext& t, const Inputs& inputs, const std::string& run_name, const PlayedClip& played,
                       const std::vector<Placement>& placements) {
  if (played.calibration) {
    t.check(run_name + ": calibrate_camera on the first frame", played.calibration->is_ok,
            played.calibration->detail);
  }
  std::vector<std::vector<Sample>> at_rest;
  std::vector<PositionValue> errors_mm;
  std::vector<PositionValue> rates_hz;
  for (const Placement& placement : placements) {
    const std::vector<Sample> samples = samples_of(played, placement);
    errors_mm.push_back(
        {placement.position, largest_error_mm(samples, *find_position(inputs.sheet, placement.position))});
    rates_hz.push_back({placement.position, seen_rate_hz(samples)});
    at_rest.push_back(samples);
  }
  check_markers(t, run_name, at_rest, inputs.sheet.markers.size());
  check_error(t, run_name, errors_mm, inputs.max_error_mm);
  check_rate(t, run_name, rates_hz, inputs.min_rate_hz);
}

// The checks of one run; a run that cannot be read, opened or played gives one failed check.
void check_run(TestContext& t, const Inputs& inputs, VisionParts& vision, std::size_t number,
               const ClipsFolder& clips) {
  const Json& run = inputs.runs[number - 1];
  const bool is_first_run = number == kFirstRun;
  const std::string run_name =
      run.is_object() && run.contains("name") ? plain_text(run.at("name")) : "run " + std::to_string(number);
  RunClip clip;
  try {
    clip = run_clip(t, inputs, run, clips.run_dir(number), is_first_run);
  } catch (const std::exception& error) {
    t.check(run_name + ": the run can be read", false, error_text(error));
    return;
  }
  std::optional<PlayedClip> played;
  try {
    played = play(vision, clip.clip_dir, is_first_run);
  } catch (const std::exception& error) {
    t.check(run_name + ": the clip can be played", false, error_text(error));
    return;
  }
  if (!played) {
    t.check(run_name + ": the clip can be opened", false, "cannot read the clip in " + clip.clip_dir.u8string());
    return;
  }
  check_played_clip(t, inputs, run_name, *played, clip.placements);
}

}  // namespace

void c_t1(TestContext& t) {
  Inputs inputs;
  std::optional<VisionParts> vision;
  try {
    inputs = read_inputs(t);
    vision.emplace(inputs);
  } catch (const std::exception& error) {
    t.check("params.json and sheet.json can be read", false, error_text(error));
    return;
  }
  if (!inputs.changed_variables.empty()) {
    std::cout << "  Vision variables changed from their defaults: " << python_repr(inputs.changed_variables) << '\n';
  }
  const ClipsFolder clips;
  for (std::size_t number = kFirstRun; number <= inputs.runs.size(); ++number) {
    check_run(t, inputs, *vision, number, clips);
  }
}

}  // namespace ondos::vision::requirement_tests
