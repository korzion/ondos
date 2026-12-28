#include "clip_run.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <iterator>
#include <map>
#include <random>
#include <system_error>
#include <utility>

#include "input_fields.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/message.h"
#include "ondos/vision/clip_format.h"
#include "ondos/vision/clip_reader.h"
#include "ondos/vision/vision_node.h"
#include "ondos/vision/vision_variables.h"
#include "test_inputs.h"

namespace ondos::vision::requirement_tests {
namespace {

namespace fs = std::filesystem;
using tests::InputError;
using tests::python_repr;

constexpr const char* kDefaultVisionConfig = "vision/config/vision_config.json";
constexpr const char* kSyntheticPlateConfig = "vision/tests/synthetic_plate_config.json";
constexpr const char* kGameMazeFiles = "shared/mazes";
constexpr double kMsPerS = 1000.0;

// The time of every frame after the first one, as recorded.
std::vector<double> recorded_frame_times_s(const fs::path& clip_dir) {
  ClipReader reader(clip_dir);
  std::vector<double> times_s;
  while (!reader.is_finished()) {
    const double offset_s = reader.next_offset_s();
    if (reader.read_frame()) {
      times_s.push_back(offset_s);
    }
  }
  return times_s;
}

std::size_t nearest_index(const std::vector<double>& times_s, double t_s) {
  const auto after = std::lower_bound(times_s.begin(), times_s.end(), t_s);
  if (after == times_s.begin()) {
    return 0;
  }
  const bool is_before_nearer = after == times_s.end() || t_s - *std::prev(after) <= *after - t_s;
  return static_cast<std::size_t>(std::distance(times_s.begin(), is_before_nearer ? std::prev(after) : after));
}

Delivered<msg::CsCommand> read_maze_command() {
  Delivered<msg::CsCommand> command;
  command.message.cmd = msg::Command::kReadMaze;
  command.t_recv_s = now_s();
  return command;
}

// Keeps what VisionNode publishes, and sends read_maze when Vision has had enough frames.
class ClipRun {
 public:
  ClipRun(EventLoop& loop, std::vector<double> frame_times_s, std::vector<int> read_maze_after_frames)
      : loop_(loop), reads_(std::move(read_maze_after_frames)) {
    playback_.frame_times_s = std::move(frame_times_s);
    std::sort(reads_.begin(), reads_.end());
  }

  void use_node(VisionNode& node) { node_ = &node; }

  // VisionNode calls it in the loop thread only (it posts what EditMonitor publishes), so no lock is needed.
  Json publish(std::string_view topic, const Json& fields) {
    const double t_s = now_s();
    if (playback_.messages.empty()) {
      // VisionNode publishes its variables spec right after it opened the clip, which is when the first frame arrives.
      playback_.start_s = t_s;
    }
    Json message = fields;
    message["seq"] = seqs_[std::string(topic)]++;
    if (topic == topics::kVisionBall) {
      frame_ = nearest_index(playback_.frame_times_s,
                             t_s - fields.at("frame_age_ms").get<double>() / kMsPerS - playback_.start_s);
      send_due_read_maze();
    }
    playback_.messages.push_back({t_s, std::string(topic), message, frame_});
    return message;
  }

  [[nodiscard]] ClipPlayback take_playback() { return std::move(playback_); }

 private:
  // Posted: the command comes after the work on this frame and before the next frame, also when the computer is slow.
  void send_due_read_maze() {
    const std::size_t frames_seen = frame_ + 1;
    while (next_read_ < reads_.size() && frames_seen >= static_cast<std::size_t>(reads_[next_read_])) {
      ++next_read_;
      loop_.post([this] { node_->on_command(read_maze_command()); });
    }
  }

  EventLoop& loop_;
  VisionNode* node_ = nullptr;
  std::vector<int> reads_;
  std::size_t next_read_ = 0;
  std::size_t frame_ = 0;
  std::map<std::string, std::int64_t> seqs_;
  ClipPlayback playback_;
};

}  // namespace

// ------------------------------------------------------------ inputs

bool is_folder_name(const Json& name) {
  if (!name.is_string()) {
    return false;
  }
  const std::string text = name.get<std::string>();
  return text != "" && text != "." && text != ".." && text.find_first_of("/\\") == std::string::npos;
}

Json names_of(const Json& entries) {
  Json names = Json::array();
  for (const Json& entry : entries) {
    names.push_back(tests::field(entry, "name"));
  }
  return names;
}

bool are_own_folder_names(const Json& names) {
  for (auto name = names.begin(); name != names.end(); ++name) {
    if (!is_folder_name(*name) || std::find(names.begin(), name, *name) != name) {
      return false;
    }
  }
  return true;
}

VisionConfig vision_config(const TestContext& t, const Json& name) {
  if (name.is_null()) {
    return load_vision_config(fs::path(ONDOS_REPO_DIR) / kDefaultVisionConfig);
  }
  if (!name.is_string()) {
    throw InputError("vision_config must be a file name or null, got " + python_repr(name));
  }
  return load_vision_config(input_path(t, name.get<std::string>()));
}

VisionConfig synthetic_plate_vision_config() {
  return load_vision_config(fs::path(ONDOS_REPO_DIR) / kSyntheticPlateConfig);
}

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

std::size_t clip_frame_count(const fs::path& clip_dir) { return recorded_frame_times_s(clip_dir).size(); }

fs::path game_maze_files_dir() { return fs::path(ONDOS_REPO_DIR) / kGameMazeFiles; }

void save_maze_files(const std::vector<MazeGrid>& mazes, const fs::path& maze_files_dir) {
  fs::create_directories(maze_files_dir);
  for (const MazeGrid& maze : mazes) {
    maze.save(maze_files_dir / fs::u8path(maze.maze_id() + ".json"));
  }
}

WorkFolder::WorkFolder(const std::string& name)
    : path_(fs::temp_directory_path() / ("ondos_" + name + "_" + std::to_string(std::random_device{}()))) {
  fs::create_directories(path_);
}

WorkFolder::~WorkFolder() {
  std::error_code ignored;
  fs::remove_all(path_, ignored);
}

// ------------------------------------------------------------ a clip through Vision

std::vector<TimedMessage> ClipPlayback::of(std::string_view topic) const {
  std::vector<TimedMessage> found;
  std::copy_if(messages.begin(), messages.end(), std::back_inserter(found),
               [topic](const TimedMessage& message) { return message.topic == topic; });
  return found;
}

ClipPlayback play_clip(const fs::path& clip_dir, const ClipSetup& setup) {
  VisionVariables variables = vision_variables(setup.variable_changes);
  VisionNodeOptions options;
  options.clip_dir = clip_dir;
  options.maze_files_dir = setup.maze_files_dir;
  options.is_edit_monitor_threaded = setup.is_edit_monitor_threaded;
  EventLoop loop;
  ClipRun run(loop, recorded_frame_times_s(clip_dir), setup.read_maze_after_frames);
  VisionNode node(
      loop, setup.config, variables,
      [&run](std::string_view topic, const Json& fields) { return run.publish(topic, fields); }, options);
  run.use_node(node);
  node.start();  // the node stops the loop after the last frame of the clip
  loop.run();
  node.stop();
  return run.take_playback();
}

bool is_measured(const Json& ball) {
  return ball.at("is_visible").get<bool>() && !ball.at("is_predicted").get<bool>() && !ball.at("meas_x_mm").is_null();
}

}  // namespace ondos::vision::requirement_tests
