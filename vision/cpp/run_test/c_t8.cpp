// C-T8 Maze change (C-R8): a hand enters, a wall is moved, the hand leaves: hand_present, then rescanning, then a new
// maze_id and route; closing the exit gives no_path. Also with a swapped plate, and with detection off (read_maze).
// Inputs: vision/fixtures/C-T8/README.md.
//
// As in vision/run_test.py: each clip plays through the whole of Vision in real time (clip_run.h), the edit detection
// in its own thread as in the program. The test keeps what Vision published with the publish times, and works out from
// the maze layouts what Vision must do.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "c_tests.h"
#include "camera_frames.h"
#include "clip_helpers.h"
#include "clip_run.h"
#include "hand_clip.h"
#include "input_fields.h"
#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/clip_writer.h"
#include "ondos/vision/vision_config.h"
#include "python_random.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;
using tests::field;
using tests::InputError;
using tests::number;
using tests::python_repr;

constexpr const char* kStateClear = "clear";  // IF-04 vision/edit_state states and reasons
constexpr const char* kStateHandPresent = "hand_present";
constexpr const char* kStateRescanning = "rescanning";
constexpr const char* kReasonNoPath = "no_path";
constexpr const char* kRouteValid = "valid";  // IF-04 plan/route status
constexpr const char* kRouteNoPath = "no_path";
constexpr const char* kDetectionVariable = "edit_detection_enabled";
constexpr int kStartReadFrame = 3;   // detection off: read_maze for the start maze, once the markers were seen
constexpr int kLateReadFrames = 10;  // detection off: read_maze this many frames after the hand, the plate still
constexpr double kMsPerS = 1000.0;
constexpr std::size_t kBoardDimensions = 2;

// D4 wall flags with the step to the neighbour behind each wall, written out here so that the test's own reachability
// does not come from the planner it checks.
struct Neighbour {
  int wall_flag;
  int row_step;
  int col_step;
};
constexpr std::array<Neighbour, 4> kNeighbours = {{{1, 1, 0}, {2, 0, 1}, {4, -1, 0}, {8, 0, -1}}};

struct Synthetic {
  HandClipLook look;
  double fps_hz = 0.0;
  double still_s = 0.0;
  double hand_s = 0.0;
  double after_s = 0.0;
  BoardPoint hand_mm;
  BoardPoint ball_mm;
};

// The frames of a clip: when the hand is there, and before which frames read_maze is sent (detection off). Of a
// synthetic clip also its length and the frame where the layout changes.
struct Timeline {
  int first_hand = 0;
  int last_hand = 0;
  std::vector<int> read_maze_frames;
  int frame_count = 0;
  int change_frame = 0;
};

struct Scenario {
  std::string name;
  bool has_detection = false;
  std::optional<MazeGrid> after;  // the layout after the change; empty = nothing changes
  Timeline timeline;
};

struct Inputs {
  double hand_within_s = 0.0;
  std::vector<MazeGrid> mazes;
  std::optional<MazeGrid> start;
  std::optional<Synthetic> synthetic;
  std::vector<Scenario> scenarios;
  VisionConfig config;
  Json variable_changes;
};

// What Vision must do after the change.
struct Expected {
  MazeGrid layout;
  std::optional<std::string> maze_id;  // empty: a new id that is no maze file's
  bool is_unchanged = false;
  std::optional<bool> has_path;  // empty: it depends on where the ball is
};

// What Vision published for one clip, with the time of the first hand frame.
struct Record {
  double hand_s = 0.0;
  std::vector<TimedMessage> edit;
  std::vector<TimedMessage> ball;
  std::vector<TimedMessage> maze;
  std::vector<TimedMessage> distance_map;
  std::vector<TimedMessage> route;
};

std::string text_of(const Json& message, const char* name) { return message.at(name).get<std::string>(); }

std::string joined(const std::vector<std::string>& texts) {
  std::string result;
  for (const std::string& text : texts) {
    result += (result.empty() ? "" : "; ") + text;
  }
  return result;
}

// ------------------------------------------------------------ inputs

int frames_in(double duration_s, double fps_hz) {
  return static_cast<int>(std::nearbyint(duration_s * fps_hz));  // Python's round()
}

BoardPoint board_point(const Json& fields, const std::string& name) {
  const std::vector<double> values = tests::numbers(fields, name, kBoardDimensions);
  return {values[0], values[1]};
}

Synthetic read_synthetic(const Json& fields) {
  Synthetic synthetic;
  synthetic.fps_hz = number(fields, "fps_hz", 0.0);
  synthetic.still_s = number(fields, "still_s", 0.0);
  synthetic.hand_s = number(fields, "hand_s", 0.0);
  synthetic.after_s = number(fields, "after_s", 0.0);
  if (synthetic.fps_hz < 1.0 || frames_in(synthetic.hand_s, synthetic.fps_hz) < 1) {
    throw InputError("fps_hz must be at least 1 and the hand must be there for one frame at least");
  }
  synthetic.look = hand_clip_look(fields);
  synthetic.hand_mm = board_point(fields, "hand_mm");
  synthetic.ball_mm = board_point(fields, "ball_mm");
  return synthetic;
}

// ASSUMPTION (#60, as in vision/run_test.py): until a maze change is recorded, the clips are synthetic camera frames:
// the plate is still for still_s, a hand is over the plate for hand_s (the layout changes halfway, under the hand),
// then the plate is still again for after_s. The ball rests at ball_mm.
Timeline synthetic_timeline(const Synthetic& synthetic, bool has_detection) {
  const int still = frames_in(synthetic.still_s, synthetic.fps_hz);
  const int hand = frames_in(synthetic.hand_s, synthetic.fps_hz);
  Timeline timeline;
  timeline.first_hand = still;
  timeline.last_hand = still + hand - 1;
  timeline.change_frame = still + hand / 2;
  timeline.frame_count = still + hand + frames_in(synthetic.after_s, synthetic.fps_hz);
  if (!has_detection) {
    timeline.read_maze_frames = {kStartReadFrame, timeline.last_hand + kLateReadFrames};
  }
  return timeline;
}

// A recorded scenario gives its hand frames and, with detection off, the frames before which read_maze is sent (the
// start maze, then the changed one).
Timeline recorded_timeline(const Json& scenario, const std::string& name, bool has_detection) {
  const std::vector<int> hand = tests::whole_numbers(scenario, "hand_frames", 2, 1);
  if (hand[0] > hand[1]) {
    throw InputError(name + ": hand_frames must be [first, last], got " + python_repr(Json(hand)));
  }
  Timeline timeline;
  timeline.first_hand = hand[0];
  timeline.last_hand = hand[1];
  if (!has_detection) {
    timeline.read_maze_frames = tests::whole_numbers(scenario, "read_maze_frames", 2, 0);
    if (timeline.read_maze_frames[0] >= hand[0] || hand[1] >= timeline.read_maze_frames[1]) {
      throw InputError(name + ": read_maze_frames must be one frame before and one after the hand");
    }
  }
  return timeline;
}

Scenario read_scenario(const TestContext& t, const Json& fields, const std::optional<Synthetic>& synthetic) {
  Scenario scenario;
  scenario.name = text_of(fields, "name");
  const Json detection = field(fields, "detection");
  if (!detection.is_boolean()) {
    throw InputError(scenario.name + ": detection must be true or false");
  }
  scenario.has_detection = detection.get<bool>();
  scenario.timeline = synthetic ? synthetic_timeline(*synthetic, scenario.has_detection)
                                : recorded_timeline(fields, scenario.name, scenario.has_detection);
  const Json after_file = field(fields, "after_maze_file");
  if (!after_file.is_null()) {
    scenario.after = MazeGrid::load(input_path(t, after_file.get<std::string>()));
    if (!scenario.after->validate()) {
      throw InputError(scenario.name + ": " + after_file.get<std::string>() + " is not a valid maze");
    }
  }
  return scenario;
}

std::vector<Scenario> read_scenarios(const TestContext& t, const Json& scenarios,
                                     const std::optional<Synthetic>& synthetic) {
  const auto is_object = [](const Json& scenario) { return scenario.is_object(); };
  if (!scenarios.is_array() || scenarios.empty() || !std::all_of(scenarios.begin(), scenarios.end(), is_object)) {
    throw InputError("scenarios must be a list of at least one scenario, got " + python_repr(scenarios));
  }
  const Json names = names_of(scenarios);
  if (!are_own_folder_names(names)) {
    throw InputError("every scenario needs a name of its own, a folder name without / or \\, got " +
                     python_repr(names));
  }
  std::vector<Scenario> read;
  for (const Json& scenario : scenarios) {
    read.push_back(read_scenario(t, scenario, synthetic));
  }
  return read;
}

// In the order of vision/run_test.py, so the first problem found is the same.
Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  Inputs inputs;
  const Json maze_file_names = field(params, "maze_files");  // copies: gcc sees a dangling reference in field()
  inputs.mazes = maze_files(t, maze_file_names);
  const Json start_file = field(params, "start_maze_file");
  const auto start = std::find(maze_file_names.begin(), maze_file_names.end(), start_file);
  if (start == maze_file_names.end()) {
    throw InputError("start_maze_file " + python_repr(start_file) + " must be one of maze_files");
  }
  inputs.start = inputs.mazes.at(static_cast<std::size_t>(std::distance(maze_file_names.begin(), start)));
  const Json synthetic = field(params, "synthetic");
  if (!synthetic.is_null()) {
    inputs.synthetic = read_synthetic(synthetic);
  }
  inputs.variable_changes = field(params, "variables");
  (void)vision_variables(inputs.variable_changes);  // checked here; every scenario sets the detection on top
  inputs.hand_within_s = number(params, "hand_within_s", 0.0);
  inputs.scenarios = read_scenarios(t, field(params, "scenarios"), inputs.synthetic);
  inputs.config = vision_config(t, field(params, "vision_config"));
  return inputs;
}

std::string summary(const Inputs& inputs) {
  return "start " + inputs.start->maze_id() + ", " + std::to_string(inputs.scenarios.size()) +
         " scenarios, hand_present within " + number_text("%g", inputs.hand_within_s) + " s";
}

// ------------------------------------------------------------ what Vision must do

// The number of cells from which the ball can roll to the exit cell (the exit cell too), by the test's own search.
std::size_t reachable_cell_count(const MazeGrid& maze) {
  std::set<std::pair<int, int>> reached = {{maze.exit_cell().row, maze.exit_cell().col}};
  std::vector<Cell> frontier = {maze.exit_cell()};
  while (!frontier.empty()) {
    const Cell cell = frontier.back();
    frontier.pop_back();
    for (const Neighbour& side : kNeighbours) {
      const Cell next{cell.row + side.row_step, cell.col + side.col_step};
      const bool is_open = (maze.walls(cell) & side.wall_flag) == 0;
      const bool is_inside = next.row >= 0 && next.row < maze.rows() && next.col >= 0 && next.col < maze.cols();
      if (is_open && is_inside && reached.insert({next.row, next.col}).second) {
        frontier.push_back(next);
      }
    }
  }
  return reached.size();
}

// True when every cell reaches the exit, false when no other cell does (a closed exit), empty in between: then whether
// there is a path depends on where the ball is, and the test does not say what to expect.
std::optional<bool> expected_path(const MazeGrid& maze) {
  const std::size_t reached = reachable_cell_count(maze);
  if (reached == static_cast<std::size_t>(maze.rows()) * static_cast<std::size_t>(maze.cols())) {
    return true;
  }
  return reached == 1 ? std::optional<bool>(false) : std::nullopt;
}

Json wall_rows(const MazeGrid& maze) { return maze.to_json().at("walls"); }

Expected expected_of(const Scenario& scenario, const Inputs& inputs) {
  if (!scenario.after) {
    return {*inputs.start, inputs.start->maze_id(), true, expected_path(*inputs.start)};
  }
  // The id of the maze file with that layout, or a new id: a changed maze gets a new immutable maze_id (IF-04).
  const MazeGrid& after = *scenario.after;
  const auto same = std::find_if(inputs.mazes.begin(), inputs.mazes.end(), [&after](const MazeGrid& maze) {
    return wall_rows(maze) == wall_rows(after) && maze.exit_cell() == after.exit_cell();
  });
  return {after, same != inputs.mazes.end() ? std::optional<std::string>(same->maze_id()) : std::nullopt, false,
          expected_path(after)};
}

// ------------------------------------------------------------ the clips

void write_synthetic_clip(const Scenario& scenario, const Inputs& inputs, const fs::path& clip_dir) {
  const Synthetic& synthetic = *inputs.synthetic;
  const Timeline& timeline = scenario.timeline;
  tests::PythonRandom random(synthetic.look.seed);
  const std::vector<double> times_s =
      tests::jittered_arrival_times_s(timeline.frame_count, synthetic.fps_hz, synthetic.look.jitter_ms, random);
  // The plate is the same in many frames: it is drawn once per layout, and the light and noise of each frame come after
  // the hand.
  const cv::Mat before = tests::camera_frame(*inputs.start, inputs.config, {}, {}, synthetic.ball_mm);
  const cv::Mat after =
      tests::camera_frame(scenario.after.value_or(*inputs.start), inputs.config, {}, {}, synthetic.ball_mm);
  const cv::Mat hand = tests::polygon_mask(tests::hand_polygons_mm(synthetic.hand_mm), inputs.config);
  ClipWriter writer(clip_dir, synthetic.fps_hz);
  for (int index = 0; index < timeline.frame_count; ++index) {
    cv::Mat frame = (index < timeline.change_frame ? before : after).clone();
    if (index >= timeline.first_hand && index <= timeline.last_hand) {
      frame.setTo(synthetic.look.hand_bgr, hand);
    }
    const auto frame_index = static_cast<std::size_t>(index);
    writer.write(tests::apply_lighting(frame, frame_light(synthetic.look, frame_index)), times_s[frame_index]);
  }
  writer.close();
}

ClipPlayback play_scenario(const fs::path& clip_dir, const Scenario& scenario, const Inputs& inputs,
                           const fs::path& maze_files_dir, bool is_edit_monitor_threaded) {
  ClipSetup setup;
  setup.config = inputs.config;
  setup.variable_changes = inputs.variable_changes;
  setup.variable_changes[kDetectionVariable] = scenario.has_detection;
  setup.maze_files_dir = maze_files_dir;
  setup.read_maze_after_frames = scenario.timeline.read_maze_frames;
  setup.is_edit_monitor_threaded = is_edit_monitor_threaded;
  return play_clip(clip_dir, setup);
}

// ------------------------------------------------------------ the checks (the texts of vision/run_test.py)

std::string edit_text(const Json& fields) {
  const Json& reason = fields.at("reason");
  return text_of(fields, "state") + (reason.is_null() ? "" : " (" + reason.get<std::string>() + ")") + " " +
         plain_text(fields.at("maze_id"));
}

std::vector<TimedMessage> from_time(const std::vector<TimedMessage>& messages, double t_s) {
  std::vector<TimedMessage> later;
  std::copy_if(messages.begin(), messages.end(), std::back_inserter(later),
               [t_s](const TimedMessage& message) { return message.t_s >= t_s; });
  return later;
}

// Before the hand the start maze was scanned: clear with its maze_id. Else the clip says nothing about C-R8.
bool check_start(TestContext& t, const std::string& name, const Record& record, const std::string& start_id) {
  const TimedMessage* last = nullptr;
  for (const TimedMessage& edit : record.edit) {
    if (edit.t_s < record.hand_s) {
      last = &edit;
    }
  }
  const bool is_usable = last != nullptr && text_of(last->message, "state") == kStateClear &&
                         plain_text(last->message.at("maze_id")) == start_id;
  t.check(name + ": clip usable (the start maze " + start_id + " is scanned before the hand)", is_usable,
          "last edit_state before the hand: " + (last != nullptr ? edit_text(last->message) : std::string("none")));
  return is_usable;
}

// C-R8: hand_present within hand_within_s of the first hand frame; with detection off never. Gives the time of the
// first hand_present after the hand came.
std::optional<double> check_hand_present(TestContext& t, const std::string& name, const Record& record,
                                         bool has_detection, double hand_within_s) {
  std::optional<double> present_s;
  for (const TimedMessage& edit : from_time(record.edit, record.hand_s)) {
    if (!present_s && text_of(edit.message, "state") == kStateHandPresent) {
      present_s = edit.t_s;
    }
  }
  const std::string delay_text = present_s ? number_text("%.2f", *present_s - record.hand_s) + " s" : "";
  if (!has_detection) {
    t.check(name + ": detection off, no hand_present", !present_s,
            present_s ? "hand_present " + delay_text + " after the hand" : "none");
    return std::nullopt;
  }
  t.check(name + ": hand_present within " + number_text("%g", hand_within_s) + " s of the hand entering",
          present_s && *present_s - record.hand_s <= hand_within_s,
          present_s ? "after " + delay_text : "no hand_present");
  return present_s;
}

// The last edit_state: clear, with the expected maze_id, and no_path exactly when the exit is closed.
std::optional<std::string> final_state_problem(const std::vector<TimedMessage>& after, const Expected& expected) {
  if (after.empty()) {
    return "ends without edit_state";
  }
  const Json& last = after.back().message;
  if (text_of(last, "state") != kStateClear) {
    return "ends " + edit_text(last);
  }
  const std::string maze_id = plain_text(last.at("maze_id"));
  if (expected.maze_id && maze_id != *expected.maze_id) {
    return "clear with " + maze_id + ", not " + *expected.maze_id;
  }
  const std::string reason = plain_text(last.at("reason"));
  if (expected.has_path && (reason == kReasonNoPath) == *expected.has_path) {
    return "reason " + reason + ", a path " + (*expected.has_path ? "is" : "is not") + " there";
  }
  return std::nullopt;
}

// hand_present (or read_maze), then rescanning, then clear with the new maze_id; no_path when the exit is closed.
void check_rescan(TestContext& t, const std::string& name, const Record& record, double edit_start_s,
                  const Expected& expected) {
  const std::vector<TimedMessage> after = from_time(record.edit, edit_start_s);
  std::vector<std::string> problems;
  if (std::none_of(after.begin(), after.end(),
                   [](const TimedMessage& edit) { return text_of(edit.message, "state") == kStateRescanning; })) {
    problems.emplace_back("no rescanning");
  }
  if (const std::optional<std::string> problem = final_state_problem(after, expected)) {
    problems.push_back(*problem);
  }
  const std::string reason = !expected.has_path ? "" : *expected.has_path ? ", no reason" : ", no_path";
  t.check(name + ": then rescanning, then clear" + reason, problems.empty(),
          problems.empty() ? edit_text(after.back().message) : joined(problems));
}

// After the change a new maze_id with the new walls (C-R8), also on plan/distance_map; unchanged walls keep the maze_id
// (5.5). Gives the last vision/maze after the hand came: the maze of the rescan.
std::optional<TimedMessage> check_new_maze(TestContext& t, const std::string& name, const Record& record,
                                           const Expected& expected, const std::vector<MazeGrid>& mazes) {
  const std::string label = name + ": vision/maze and plan/distance_map " +
                            (expected.is_unchanged ? "keep the maze_id" : "with a new maze_id and the new walls");
  const std::vector<TimedMessage> after = from_time(record.maze, record.hand_s);
  if (after.empty()) {
    t.check(label, false, "no vision/maze after the hand");
    return std::nullopt;
  }
  const TimedMessage& newest = after.back();
  const std::string maze_id = text_of(newest.message, "maze_id");
  const bool is_id_right =
      expected.maze_id ? maze_id == *expected.maze_id
                       : std::none_of(mazes.begin(), mazes.end(),
                                      [&maze_id](const MazeGrid& maze) { return maze.maze_id() == maze_id; });
  const Cell exit_cell = expected.layout.exit_cell();
  const bool is_layout_right = newest.message.at("walls") == wall_rows(expected.layout) &&
                               newest.message.at("exit_cell") == Json{{"row", exit_cell.row}, {"col", exit_cell.col}};
  // VisionNode publishes plan/distance_map right after vision/maze (IF-04: both carry the same maze_id).
  const std::vector<TimedMessage> maps = from_time(record.distance_map, newest.t_s);
  const bool has_map = std::any_of(maps.begin(), maps.end(), [&maze_id](const TimedMessage& map) {
    return text_of(map.message, "maze_id") == maze_id;
  });
  t.check(label, is_id_right && is_layout_right && has_map,
          maze_id + " (" + text_of(newest.message, "source") + ")" + (is_layout_right ? "" : ", other walls") +
              (has_map ? "" : ", no plan/distance_map with that id"));
  return newest;
}

// C.8: a hand in the playfield stops the routes until a new scan is valid.
// ASSUMPTION (#60, as the one-frame tolerance of C-T5): the edit state is decided in its own thread and reaches the
// frame loop later, so the first frame that arrives after hand_present was published may still carry the old route. The
// routes of every later frame count.
void check_routes_stop(TestContext& t, const std::string& name, const Record& record, double present_s,
                       double new_maze_s) {
  const std::string label = name + ": no plan/route from hand_present until the new scan (C.8)";
  // The arrival of the frame of every vision/ball, by its seq: published minus frame_age_ms (IF-04).
  std::map<std::int64_t, double> arrival_s;
  std::optional<double> first_frame_s;
  for (const TimedMessage& ball : record.ball) {
    const double t_s = ball.t_s - ball.message.at("frame_age_ms").get<double>() / kMsPerS;
    arrival_s[ball.message.at("seq").get<std::int64_t>()] = t_s;
    if (t_s >= present_s && (!first_frame_s || t_s < *first_frame_s)) {
      first_frame_s = t_s;
    }
  }
  if (!first_frame_s) {
    t.check(label, false, "no frame after it");
    return;
  }
  std::size_t route_count = 0;
  std::set<std::string> maze_ids;
  for (const TimedMessage& route : record.route) {
    const auto ball = arrival_s.find(route.message.at("ball_seq").get<std::int64_t>());
    const double frame_s = ball != arrival_s.end() ? ball->second : route.t_s;
    if (route.t_s < new_maze_s && frame_s > *first_frame_s) {
      ++route_count;
      maze_ids.insert(text_of(route.message, "maze_id"));
    }
  }
  t.check(label, route_count == 0,
          route_count == 0 ? "none in " + number_text("%.1f", new_maze_s - present_s) + " s"
                           : std::to_string(route_count) + " routes of " + python_repr(Json(maze_ids)) +
                                 " in between");
}

// C-R8: after the new maze every route is on it (old routes are never published again), and one comes; its status is
// no_path when the exit cannot be reached.
void check_new_routes(TestContext& t, const std::string& name, const Record& record, const TimedMessage& new_maze,
                      const Expected& expected) {
  const std::string maze_id = text_of(new_maze.message, "maze_id");
  const std::vector<TimedMessage> after = from_time(record.route, new_maze.t_s);
  std::set<std::string> old_ids;
  std::set<std::string> statuses;
  for (const TimedMessage& route : after) {
    statuses.insert(text_of(route.message, "status"));
    if (text_of(route.message, "maze_id") != maze_id) {
      old_ids.insert(text_of(route.message, "maze_id"));
    }
  }
  const std::string statuses_text = python_repr(Json(statuses));
  std::string status_problem;
  if (expected.has_path) {
    const std::string wanted = *expected.has_path ? kRouteValid : kRouteNoPath;
    if (statuses != std::set<std::string>{wanted}) {
      status_problem = "; status " + statuses_text + ", not " + wanted;
    }
  }
  t.check(name + ": after the new scan only routes of " + maze_id,
          !after.empty() && old_ids.empty() && status_problem.empty(),
          std::to_string(after.size()) + " routes, status " + statuses_text +
              (old_ids.empty() ? "" : "; routes of the old maze " + python_repr(Json(old_ids))) + status_problem);
}

// The checks of a clip that was played: record.hand_s and the messages are known.
void check_record(TestContext& t, const Scenario& scenario, const Inputs& inputs, const Record& record,
                  std::optional<double> late_read_s) {
  const std::string& name = scenario.name;
  if (!check_start(t, name, record, inputs.start->maze_id())) {
    return;
  }
  const Expected expected = expected_of(scenario, inputs);
  const std::optional<double> present_s =
      check_hand_present(t, name, record, scenario.has_detection, inputs.hand_within_s);
  check_rescan(t, name, record, late_read_s ? *late_read_s : present_s.value_or(record.hand_s), expected);
  const std::optional<TimedMessage> new_maze = check_new_maze(t, name, record, expected, inputs.mazes);
  if (!new_maze) {
    return;
  }
  if (present_s) {
    check_routes_stop(t, name, record, *present_s, new_maze->t_s);
  }
  check_new_routes(t, name, record, *new_maze, expected);
}

void check_scenario(TestContext& t, const Scenario& scenario, const Inputs& inputs, const fs::path& work_dir,
                    bool is_edit_monitor_threaded) {
  const std::string usable_check = scenario.name + ": clip usable (the start maze is scanned before the hand)";
  fs::path clip_dir = t.fixture_dir() / fs::u8path(scenario.name);
  if (inputs.synthetic) {
    clip_dir = work_dir / "clips" / fs::u8path(scenario.name);
    fs::create_directories(clip_dir.parent_path());
    write_synthetic_clip(scenario, inputs, clip_dir);
  }
  std::error_code error;
  if (!fs::is_directory(clip_dir, error)) {
    t.check(usable_check, false, "no " + scenario.name + "/ clip");
    return;
  }
  const ClipPlayback playback =
      play_scenario(clip_dir, scenario, inputs, work_dir / "maze_files", is_edit_monitor_threaded);
  const std::size_t frame_count = playback.frame_times_s.size();
  const Timeline& timeline = scenario.timeline;
  if (static_cast<std::size_t>(timeline.last_hand) >= frame_count) {
    t.check(usable_check, false,
            "hand_frames end at " + std::to_string(timeline.last_hand) + ", the clip has " +
                std::to_string(frame_count) + " frames");
    return;
  }
  std::optional<double> late_read_s;
  if (!timeline.read_maze_frames.empty()) {
    // read_maze is sent when Vision has had this many frames: after the arrival of the last of them.
    const auto frames_before = static_cast<std::size_t>(timeline.read_maze_frames.back());
    late_read_s = playback.arrival_s(std::min(frames_before, frame_count) - 1);
  }
  const Record record{playback.arrival_s(static_cast<std::size_t>(timeline.first_hand)),
                      playback.of(topics::kVisionEditState),
                      playback.of(topics::kVisionBall),
                      playback.of(topics::kVisionMaze),
                      playback.of(topics::kPlanDistanceMap),
                      playback.of(topics::kPlanRoute)};
  check_record(t, scenario, inputs, record, late_read_s);
}

}  // namespace

void c_t8_with(TestContext& t, bool is_edit_monitor_threaded) {
  const std::optional<Inputs> inputs = checked_inputs(t, [&t] { return read_inputs(t); }, summary);
  if (!inputs) {
    return;
  }
  const WorkFolder work("c_t8");
  save_maze_files(inputs->mazes, work.path() / "maze_files");
  for (const Scenario& scenario : inputs->scenarios) {
    check_scenario(t, scenario, *inputs, work.path(), is_edit_monitor_threaded);
  }
}

void c_t8(TestContext& t) { c_t8_with(t, true); }

}  // namespace ondos::vision::requirement_tests
