// C-T3 Maze scan (C-R3): at least 8 of 10 scans of every test maze fully correct, invalid and unstable scans not
// published, and with the ball on the exit marker exit_hidden and nothing published. Inputs:
// vision/fixtures/C-T3/README.md.
//
// Every clip is played through VisionNode as `vision --clip` plays it (BoardCalibrator, MazeReader, MazeScanPath), and
// read_maze is sent after read_maze_after_frames frames, as vision/run_test.py does. The test keeps what VisionNode
// publishes on vision/maze and the reason of the read_maze reply (sys/reply/vision) of a scan that ends without a maze.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <vector>

#include "c_tests.h"
#include "camera_frames.h"
#include "clip_helpers.h"
#include "input_fields.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/message.h"
#include "ondos/test_suite.h"
#include "ondos/vision/clip_reader.h"
#include "ondos/vision/vision_config.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"
#include "python_random.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;
using tests::field;
using tests::InputError;
using tests::number;
using tests::number_range;
using tests::python_repr;
using tests::whole_number;

constexpr const char* kScanClipPrefix = "scan-";
constexpr const char* kExitHiddenClip = "exit-hidden";
constexpr const char* kUnstableClip = "unstable";
constexpr const char* kDiffersClip = "differs";
constexpr const char* kReasonExitHidden = "exit_hidden";  // IF-04 edit_state reasons
constexpr const char* kReasonScanDiffers = "scan_differs";
// IF-04 vision/maze sources: a maze file confirmed by the scan, and a scan that is no maze file
constexpr const char* kSourceFileChecked = "file_checked";
constexpr const char* kSourceScan = "scan";
const Cell kChangedWallCell{3, 3};  // the unstable and differs clips move the E wall of this inner cell
constexpr std::uint64_t kNoiseSeeds = std::uint64_t{1} << 31;  // each synthetic clip draws its noise seed from this
constexpr int kFramesPerScan = 2;  // IF-04: two scans in a row must agree, one per frame
constexpr int kScanNumberWidth = 2;  // scan-01 … scan-10
constexpr const char* kDefaultVisionConfig = "vision/config/vision_config.json";
constexpr const char* kRequestId = "c-t3-read-maze";
// D4 wall flags, written out here so that the test's validity rule does not come from the code it checks.
constexpr int kWallN = 1;
constexpr int kWallE = 2;
constexpr int kWallS = 4;
constexpr int kWallW = 8;

struct Synthetic {
  int frames_per_clip = 0;
  double fps_hz = 0.0;
  int seed = 0;
  std::vector<double> gain;
  std::vector<double> offset;
  std::vector<double> noise_sigma;
  std::vector<double> blur_sigma_px;
  double shift_px = 0.0;
  double rotation_deg = 0.0;
  double perspective_per_mm = 0.0;
};

struct Inputs {
  std::vector<MazeGrid> mazes;
  VisionConfig config;
  VisionVariables variables;
  std::optional<Synthetic> synthetic;
  int scans_per_maze = 0;
  int min_correct_scans = 0;
  int read_maze_after_frames = 0;
};

// What Vision published for one clip: the vision/maze messages, and the reasons of the read_maze replies that were
// not done (empty when no scan ran).
struct ScanResult {
  std::vector<Json> published;
  std::vector<std::string> reasons;
};

// A folder for the maze files and the synthetic clips, deleted with them when the test ends.
class WorkFolder {
 public:
  WorkFolder() : path_(fs::temp_directory_path() / ("ondos_c_t3_" + std::to_string(std::random_device{}()))) {
    fs::create_directories(path_);
  }
  ~WorkFolder() {
    std::error_code ignored;
    fs::remove_all(path_, ignored);
  }
  WorkFolder(const WorkFolder&) = delete;
  WorkFolder& operator=(const WorkFolder&) = delete;

  [[nodiscard]] const fs::path& path() const { return path_; }

 private:
  fs::path path_;
};

std::string joined(const std::vector<std::string>& texts, const std::string& separator) {
  std::string result;
  for (const std::string& text : texts) {
    result += (result.empty() ? "" : separator) + text;
  }
  return result;
}

// ------------------------------------------------------------ inputs

Synthetic synthetic_of(const Json& fields, int read_maze_after_frames) {
  // every clip must reach the two frames of the scan after read_maze
  Synthetic synthetic;
  synthetic.frames_per_clip = whole_number(fields, "frames_per_clip", read_maze_after_frames + kFramesPerScan);
  synthetic.fps_hz = number(fields, "fps_hz", 1.0);
  synthetic.seed = whole_number(fields, "seed", 0);
  synthetic.gain = number_range(fields, "gain");
  synthetic.offset = number_range(fields, "offset");
  synthetic.noise_sigma = number_range(fields, "noise_sigma");
  synthetic.blur_sigma_px = number_range(fields, "blur_sigma_px");
  synthetic.shift_px = number(fields, "shift_px", 0.0);
  synthetic.rotation_deg = number(fields, "rotation_deg", 0.0);
  synthetic.perspective_per_mm = number(fields, "perspective_per_mm", 0.0);
  return synthetic;
}

// The test mazes: at least one, each valid, each with its own maze_id.
std::vector<MazeGrid> maze_files(const TestContext& t, const Json& names) {
  const auto is_name = [](const Json& name) { return name.is_string(); };
  const bool is_list_of_names = names.is_array() && !names.empty() && std::all_of(names.begin(), names.end(), is_name);
  if (!is_list_of_names) {
    throw InputError("maze_files must be a list of at least one maze file name, got " + python_repr(names));
  }
  std::vector<MazeGrid> mazes;
  Json invalid = Json::array();
  for (const Json& name : names) {
    mazes.push_back(MazeGrid::load(input_path(t, name.get<std::string>())));
    if (!mazes.back().validate()) {
      invalid.push_back(name);
    }
  }
  if (!invalid.empty()) {
    throw InputError("maze files that are not valid: " + python_repr(invalid));
  }
  for (std::size_t i = 0; i < mazes.size(); ++i) {
    for (std::size_t j = i + 1; j < mazes.size(); ++j) {
      if (mazes[i].maze_id() == mazes[j].maze_id()) {
        throw InputError("two maze files have the same maze_id");
      }
    }
  }
  return mazes;
}

// The Vision configuration of the input: vision/config/vision_config.json for null.
VisionConfig vision_config(const TestContext& t, const Json& name) {
  if (name.is_null()) {
    return load_vision_config(input_path(t, kDefaultVisionConfig));
  }
  if (!name.is_string()) {
    throw InputError("vision_config must be a file name or null, got " + python_repr(name));
  }
  return load_vision_config(input_path(t, name.get<std::string>()));
}

// In the order of vision/run_test.py, so the first problem found is the same.
Inputs read_inputs(const TestContext& t) {
  const Json params = t.load_json("params.json");
  Inputs inputs;
  inputs.scans_per_maze = whole_number(params, "scans_per_maze", 1);
  inputs.min_correct_scans = whole_number(params, "min_correct_scans", 1);
  if (inputs.min_correct_scans > inputs.scans_per_maze) {
    throw InputError("min_correct_scans " + std::to_string(inputs.min_correct_scans) + " is more than scans_per_maze " +
                     std::to_string(inputs.scans_per_maze));
  }
  inputs.read_maze_after_frames = whole_number(params, "read_maze_after_frames", 0);
  const Json synthetic = field(params, "synthetic");  // a copy: gcc sees a dangling reference in field()
  if (!synthetic.is_null()) {
    inputs.synthetic = synthetic_of(synthetic, inputs.read_maze_after_frames);
  }
  inputs.mazes = maze_files(t, field(params, "maze_files"));
  inputs.config = vision_config(t, field(params, "vision_config"));
  inputs.variables = vision_variables(field(params, "variables"));
  return inputs;
}

std::string summary(const Inputs& inputs) {
  std::vector<std::string> ids;
  for (const MazeGrid& maze : inputs.mazes) {
    ids.push_back(maze.maze_id());
  }
  return joined(ids, ", ") + "; " + std::to_string(inputs.min_correct_scans) + " of " +
         std::to_string(inputs.scans_per_maze) + " scans";
}

void save_maze_files(const std::vector<MazeGrid>& mazes, const fs::path& maze_files_dir) {
  fs::create_directories(maze_files_dir);
  for (const MazeGrid& maze : mazes) {
    maze.save(maze_files_dir / (maze.maze_id() + ".json"));
  }
}

// ------------------------------------------------------------ synthetic clips
// ASSUMPTION (#55, as in vision/run_test.py): until the plate is recorded under lab light, the scans are synthetic
// camera frames of the maze files (tests/camera_frames.h): every clip has its own light and plate pose, drawn from the
// ranges in params.json with Python's random numbers, and every frame its own camera noise (C++'s random numbers, so
// a noisy frame is not Python's). Recorded clips of the real plate are checked the same way.

double uniform_in(tests::PythonRandom& rng, const std::vector<double>& value_range) {
  return rng.uniform(value_range[0], value_range[1]);
}

// One clip's plate pose and light, drawn in the order of vision/run_test.py.
std::pair<tests::CameraPose, tests::Lighting> pose_and_light(tests::PythonRandom& rng, const Synthetic& synthetic) {
  tests::CameraPose pose;
  pose.shift_x_px = rng.uniform(-synthetic.shift_px, synthetic.shift_px);
  pose.shift_y_px = rng.uniform(-synthetic.shift_px, synthetic.shift_px);
  pose.rotation_deg = rng.uniform(-synthetic.rotation_deg, synthetic.rotation_deg);
  pose.perspective_per_mm = rng.uniform(-synthetic.perspective_per_mm, synthetic.perspective_per_mm);
  tests::Lighting light;
  light.gain = uniform_in(rng, synthetic.gain);
  light.offset = uniform_in(rng, synthetic.offset);
  light.noise_sigma = uniform_in(rng, synthetic.noise_sigma);
  light.blur_sigma_px = uniform_in(rng, synthetic.blur_sigma_px);
  light.seed = static_cast<unsigned int>(rng.randrange(kNoiseSeeds));
  return {pose, light};
}

// One frame per maze in turn, each with its own camera noise.
std::vector<cv::Mat> clip_frames(const std::vector<MazeGrid>& mazes, const VisionConfig& config,
                                 const tests::CameraPose& pose, const tests::Lighting& light,
                                 std::optional<BoardPoint> ball_mm = std::nullopt) {
  std::vector<cv::Mat> frames;
  for (std::size_t index = 0; index < mazes.size(); ++index) {
    tests::Lighting frame_light = light;
    frame_light.seed = light.seed + static_cast<unsigned int>(index);
    frames.push_back(tests::camera_frame(mazes[index], config, pose, frame_light, ball_mm));
  }
  return frames;
}

// The maze with the E wall of kChangedWallCell (and so the W wall of its neighbour) toggled; the same maze_id.
MazeGrid with_moved_wall(const MazeGrid& maze) {
  Json fields = maze.to_json();
  Json& walls = fields.at("walls");
  const auto row = static_cast<std::size_t>(kChangedWallCell.row);
  const auto col = static_cast<std::size_t>(kChangedWallCell.col);
  walls.at(row).at(col) = walls.at(row).at(col).get<int>() ^ kWallE;
  walls.at(row).at(col + 1) = walls.at(row).at(col + 1).get<int>() ^ kWallW;
  return MazeGrid::from_json(fields);
}

std::string scan_clip_name(int number) {
  std::string digits = std::to_string(number);
  digits.insert(0, static_cast<std::size_t>(std::max(0, kScanNumberWidth - static_cast<int>(digits.size()))), '0');
  return kScanClipPrefix + digits;
}

// The clips of the input folder layout, from the maze files: <maze_id>/scan-NN for every maze; with the first maze:
// exit-hidden (the ball on the exit marker), unstable (a wall that moves between two frames) and differs (that wall
// moved in every frame, a layout that is in no maze file).
void write_synthetic_clips(const Inputs& inputs, const fs::path& clips_dir) {
  const Synthetic& synthetic = *inputs.synthetic;
  tests::PythonRandom rng(static_cast<std::uint32_t>(synthetic.seed));
  const auto frame_count = static_cast<std::size_t>(synthetic.frames_per_clip);
  for (const MazeGrid& maze : inputs.mazes) {
    for (int number = 1; number <= inputs.scans_per_maze; ++number) {
      const auto [pose, light] = pose_and_light(rng, synthetic);
      tests::write_clip(clips_dir / maze.maze_id() / scan_clip_name(number),
                        clip_frames(std::vector<MazeGrid>(frame_count, maze), inputs.config, pose, light),
                        synthetic.fps_hz);
    }
  }
  const MazeGrid& first = inputs.mazes.front();
  const MazeGrid moved = with_moved_wall(first);
  tests::write_clip(clips_dir / kExitHiddenClip,
                    clip_frames(std::vector<MazeGrid>(frame_count, first), inputs.config, {}, {}, first.exit_mm()),
                    synthetic.fps_hz);
  std::vector<MazeGrid> alternating;
  for (std::size_t index = 0; index < frame_count; ++index) {
    alternating.push_back(index % 2 == 0 ? first : moved);
  }
  tests::write_clip(clips_dir / kUnstableClip, clip_frames(alternating, inputs.config, {}, {}), synthetic.fps_hz);
  tests::write_clip(clips_dir / kDiffersClip,
                    clip_frames(std::vector<MazeGrid>(frame_count, moved), inputs.config, {}, {}), synthetic.fps_hz);
}

// ------------------------------------------------------------ one clip through Vision

// When read_maze is sent, from the start of the clip: halfway between frame after_frames - 1 and frame after_frames,
// so it reaches Vision after that many frames (the clip frames play at their recorded times). Nothing when the clip
// has no frame after them; 0 sends it before the first frame.
std::optional<double> read_maze_offset_s(const fs::path& clip_dir, int after_frames) {
  if (after_frames == 0) {
    return 0.0;
  }
  ClipReader reader(clip_dir);
  double last_offset_s = 0.0;
  for (int frame = 0; frame < after_frames; ++frame) {
    if (reader.is_finished()) {
      return std::nullopt;
    }
    last_offset_s = reader.next_offset_s();
    (void)reader.read_frame();
  }
  if (reader.is_finished()) {
    return std::nullopt;
  }
  return (last_offset_s + reader.next_offset_s()) / 2;
}

Delivered<msg::CsCommand> read_maze_command() {
  Delivered<msg::CsCommand> command;
  command.message.cmd = msg::Command::kReadMaze;
  command.message.request_id = kRequestId;
  command.t_recv_s = now_s();
  return command;
}

// The vision/maze messages and the read_maze replies of one clip; the other messages are only counted for their seq.
class ScanRecorder {
 public:
  Json publish(std::string_view topic, const Json& fields) {
    Json message = fields;
    message["seq"] = seqs_[std::string(topic)]++;
    if (topic == topics::kVisionMaze) {
      result_.published.push_back(fields);
    } else if (topic == topics::sys_reply(kProgramId)) {
      keep_reason(fields);
    }
    return message;
  }

  [[nodiscard]] const ScanResult& result() const { return result_; }

 private:
  void keep_reason(const Json& reply) {
    const bool is_answer = reply.at("request_id") == kRequestId && reply.at("result") != "accepted" &&
                           reply.at("result") != "done";
    if (is_answer) {
      result_.reasons.push_back(reply.at("reason").is_string() ? reply.at("reason").get<std::string>() : "null");
    }
  }

  ScanResult result_;
  std::map<std::string, std::int64_t> seqs_;
};

// Plays one clip through Vision as `vision --clip` does, with read_maze after the first frames. EditMonitor runs in
// the loop, so a clip gives the same result on the fakes' virtual clock as on the real one.
ScanResult scan_clip(const fs::path& clip_dir, const Inputs& inputs, const fs::path& maze_files_dir) {
  const std::optional<double> command_offset_s = read_maze_offset_s(clip_dir, inputs.read_maze_after_frames);
  EventLoop loop;
  VisionVariables variables = inputs.variables;
  ScanRecorder recorder;
  VisionNodeOptions options;
  options.clip_dir = clip_dir;
  options.maze_files_dir = maze_files_dir;
  options.is_edit_monitor_threaded = false;
  VisionNode node(
      loop, inputs.config, variables,
      [&recorder](std::string_view topic, const Json& fields) { return recorder.publish(topic, fields); }, options);
  node.start();  // the node stops the loop after the last frame of the clip
  if (command_offset_s) {
    const auto delay = std::chrono::milliseconds(std::lround(*command_offset_s * 1000.0));
    loop.call_after(delay, [&node] { node.on_command(read_maze_command()); });
  }
  loop.run();
  node.stop();
  return recorder.result();
}

// ------------------------------------------------------------ the checks (the texts of vision/run_test.py)

Json cell_json(std::optional<Cell> cell) {
  return cell ? Json{{"row", cell->row}, {"col", cell->col}} : Json(nullptr);
}

// C-R3 "all walls, start and exit correct". ASSUMPTION (#55): the plate has no start marker (IF-04), so the start is
// correct when it is the start cell of the maze file the scan was matched with.
bool is_fully_correct(const Json& fields, const MazeGrid& maze) {
  Json walls = Json::array();
  for (int row = 0; row < maze.rows(); ++row) {
    Json row_flags = Json::array();
    for (int col = 0; col < maze.cols(); ++col) {
      row_flags.push_back(maze.walls(Cell{row, col}));
    }
    walls.push_back(row_flags);
  }
  return fields.at("walls") == walls && fields.at("exit_cell") == cell_json(maze.exit_cell()) &&
         fields.at("start_cell") == cell_json(maze.start_cell());
}

std::string at_cell(int row, int col) { return " at " + std::to_string(row) + "," + std::to_string(col); }

// What makes a published maze invalid, by the test's own rule (D4): the outer borders are closed and every inner wall
// is on both of its cells.
std::vector<std::string> layout_problems(const Json& fields) {
  const Json& walls = fields.at("walls");
  const int rows = fields.at("rows").get<int>();
  const int cols = fields.at("cols").get<int>();
  const auto flags_at = [&walls](int row, int col) {
    return walls.at(static_cast<std::size_t>(row)).at(static_cast<std::size_t>(col)).get<int>();
  };
  std::vector<std::string> problems;
  for (int row = 0; row < rows; ++row) {
    for (int col = 0; col < cols; ++col) {
      const int flags = flags_at(row, col);
      const bool has_open_border = (row == 0 && (flags & kWallS) == 0) || (row == rows - 1 && (flags & kWallN) == 0) ||
                                   (col == 0 && (flags & kWallW) == 0) || (col == cols - 1 && (flags & kWallE) == 0);
      if (has_open_border) {
        problems.push_back("open border" + at_cell(row, col));
      }
      if (col + 1 < cols && ((flags & kWallE) != 0) != ((flags_at(row, col + 1) & kWallW) != 0)) {
        problems.push_back("E/W walls disagree" + at_cell(row, col));
      }
      if (row + 1 < rows && ((flags & kWallN) != 0) != ((flags_at(row + 1, col) & kWallS) != 0)) {
        problems.push_back("N/S walls disagree" + at_cell(row, col));
      }
    }
  }
  return problems;
}

// C-R3: a scan is published as a maze file (source file_checked, its maze_id) only when it is that file; a scan that
// differs is marked (source scan, an id of its own).
std::optional<std::string> marking_problem(const Json& fields, const std::vector<MazeGrid>& mazes) {
  const std::string maze_id = fields.at("maze_id").get<std::string>();
  const auto same_id = std::find_if(mazes.begin(), mazes.end(),
                                    [&maze_id](const MazeGrid& maze) { return maze.maze_id() == maze_id; });
  if (fields.at("source") == kSourceFileChecked) {
    if (same_id == mazes.end() || !is_fully_correct(fields, *same_id)) {
      return maze_id + " published as a file it does not equal";
    }
  } else if (same_id != mazes.end()) {
    return "a scan published under the id of the file " + maze_id;
  }
  return std::nullopt;
}

std::string outcome_text(const ScanResult& result) {
  if (!result.published.empty()) {
    const Json& first = result.published.front();
    return "published " + first.at("maze_id").get<std::string>() + " (" + first.at("source").get<std::string>() + ")";
  }
  return "not published (" + (result.reasons.empty() ? std::string("no scan ran") : joined(result.reasons, ", ")) +
         ")";
}

struct Setup {
  const Inputs& inputs;
  fs::path maze_files_dir;
};

std::vector<fs::path> scan_clips(const fs::path& maze_dir) {
  std::vector<fs::path> clips;
  std::error_code no_folder;
  for (const fs::directory_entry& entry : fs::directory_iterator(maze_dir, no_folder)) {
    if (entry.path().filename().string().rfind(kScanClipPrefix, 0) == 0) {
      clips.push_back(entry.path());
    }
  }
  std::sort(clips.begin(), clips.end());
  return clips;
}

// The scans of one test maze: at least min_correct_scans of them fully correct.
void check_maze(TestContext& t, const MazeGrid& maze, const fs::path& maze_dir, const Setup& setup,
                std::vector<Json>& published_all) {
  const std::vector<fs::path> clips = scan_clips(maze_dir);
  int correct = 0;
  std::vector<std::string> failed;
  for (const fs::path& clip : clips) {
    const ScanResult result = scan_clip(clip, setup.inputs, setup.maze_files_dir);
    published_all.insert(published_all.end(), result.published.begin(), result.published.end());
    if (result.published.size() == 1 && is_fully_correct(result.published.front(), maze)) {
      ++correct;
    } else {
      failed.push_back(clip.filename().string() + ": " + outcome_text(result));
    }
  }
  const int min_correct = setup.inputs.min_correct_scans;
  const int scans = setup.inputs.scans_per_maze;
  t.check(maze.maze_id() + ": at least " + std::to_string(min_correct) + " of " + std::to_string(scans) +
              " scans fully correct",
          static_cast<int>(clips.size()) == scans && correct >= min_correct,
          std::to_string(correct) + " of " + std::to_string(clips.size()) + " correct" +
              (failed.empty() ? "" : "; " + joined(failed, "; ")));
}

// A scan that must not be published: nothing on vision/maze, and the reason of IF-04.
void check_not_published(TestContext& t, const std::string& name, const fs::path& clip_dir, const Setup& setup,
                         const std::string& reason) {
  const std::string check_name = name + ": " + reason + ", nothing published";
  if (!fs::is_directory(clip_dir)) {
    t.check(check_name, false, "no " + clip_dir.filename().string() + "/ clip in the input");
    return;
  }
  const ScanResult result = scan_clip(clip_dir, setup.inputs, setup.maze_files_dir);
  t.check(check_name, result.published.empty() && result.reasons == std::vector<std::string>{reason},
          outcome_text(result));
}

// C-R3: a scan that differs from every maze file is published, marked as a scan with an id of its own.
void check_differs(TestContext& t, const fs::path& clip_dir, const Setup& setup, std::vector<Json>& published_all) {
  const ScanResult result = scan_clip(clip_dir, setup.inputs, setup.maze_files_dir);
  published_all.insert(published_all.end(), result.published.begin(), result.published.end());
  const std::vector<MazeGrid>& mazes = setup.inputs.mazes;
  const bool is_marked =
      result.published.size() == 1 && result.published.front().at("source") == kSourceScan &&
      std::none_of(mazes.begin(), mazes.end(), [&result](const MazeGrid& maze) {
        return result.published.front().at("maze_id") == maze.maze_id();
      });
  t.check("a scan that is no maze file: published as a scan with an id of its own", is_marked, outcome_text(result));
}

// C-R3: an invalid scan is never published, and a scan that differs from the maze file is marked.
void check_published_mazes(TestContext& t, const std::vector<Json>& published, const std::vector<MazeGrid>& mazes) {
  std::vector<std::string> problems;
  for (const Json& fields : published) {
    const std::string maze_id = fields.at("maze_id").get<std::string>();
    for (const std::string& problem : layout_problems(fields)) {
      problems.push_back(maze_id + ": " + problem);
    }
    if (const std::optional<std::string> marking = marking_problem(fields, mazes)) {
      problems.push_back(*marking);
    }
  }
  t.check("every published maze is valid, and published as a maze file only when it is that file", problems.empty(),
          std::to_string(published.size()) + " published" + (problems.empty() ? "" : "; " + joined(problems, "; ")));
}

// unstable/ and differs/ may be left out of recorded inputs (the pass criterion of C-T3 does not name them).
bool has_optional_clip(const fs::path& clip_dir) {
  if (fs::is_directory(clip_dir)) {
    return true;
  }
  std::cout << "  no " << clip_dir.filename().string() << "/ clip in the input (optional): not checked\n";
  return false;
}

}  // namespace

void c_t3(TestContext& t) {
  const std::optional<Inputs> inputs = checked_inputs(t, [&t] { return read_inputs(t); }, summary);
  if (!inputs) {
    return;
  }
  const WorkFolder work;
  const Setup setup{*inputs, work.path() / "maze_files"};
  save_maze_files(inputs->mazes, setup.maze_files_dir);
  fs::path clips_dir = t.fixture_dir();
  if (inputs->synthetic) {
    clips_dir = work.path() / "clips";
    write_synthetic_clips(*inputs, clips_dir);
    std::cout << "  synthetic clips of the maze files (seed " << inputs->synthetic->seed << ")\n";
  }
  std::vector<Json> published;
  for (const MazeGrid& maze : inputs->mazes) {
    check_maze(t, maze, clips_dir / maze.maze_id(), setup, published);
  }
  check_not_published(t, "ball on the exit marker", clips_dir / kExitHiddenClip, setup, kReasonExitHidden);
  if (has_optional_clip(clips_dir / kUnstableClip)) {
    check_not_published(t, "a wall moves between the two frames of a scan", clips_dir / kUnstableClip, setup,
                        kReasonScanDiffers);
  }
  if (has_optional_clip(clips_dir / kDiffersClip)) {
    check_differs(t, clips_dir / kDiffersClip, setup, published);
  }
  check_published_mazes(t, published, inputs->mazes);
}

}  // namespace ondos::vision::requirement_tests
