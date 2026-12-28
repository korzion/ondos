// What the C requirement tests that play clips share (vision/run_test.py): the inputs of a clip (the Vision
// configuration, the maze files, a folder for what the test writes) and a clip played through the whole of Vision, as
// `vision --clip` plays it, with what Vision published (_FrameBus and CommandGrabber in Python).
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/test_suite.h"
#include "ondos/vision/vision_config.h"

namespace ondos::vision::requirement_tests {

// ------------------------------------------------------------ inputs

// A clip name is a folder in the input (or the temporary) folder, never a path out of it ("../x").
bool is_folder_name(const Json& name);

// The names of the clips or scenarios of a list, for the check that each has one of its own. Throws MissingFieldError
// for an entry without a name.
Json names_of(const Json& entries);
bool are_own_folder_names(const Json& names);

// The Vision configuration of the input: vision/config/vision_config.json (the real plate) for null.
VisionConfig vision_config(const TestContext& t, const Json& name);
// The plate that the synthetic clips of C-T4 and C-T6 are drawn on: vision/tests/synthetic_plate_config.json.
VisionConfig synthetic_plate_vision_config();

// The maze files of a list of names: at least one, each valid, each with its own maze_id.
std::vector<MazeGrid> maze_files(const TestContext& t, const Json& names);

// The number of frames of a clip folder: the rows of its arrival_times.csv.
std::size_t clip_frame_count(const std::filesystem::path& clip_dir);

// shared/mazes/, the maze files of a game.
std::filesystem::path game_maze_files_dir();
void save_maze_files(const std::vector<MazeGrid>& mazes, const std::filesystem::path& maze_files_dir);

// A folder for the maze files and the clips a test writes, deleted with them when the test ends.
class WorkFolder {
 public:
  explicit WorkFolder(const std::string& name);
  ~WorkFolder();
  WorkFolder(const WorkFolder&) = delete;
  WorkFolder& operator=(const WorkFolder&) = delete;
  WorkFolder(WorkFolder&&) = delete;
  WorkFolder& operator=(WorkFolder&&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

// ------------------------------------------------------------ a clip through Vision

struct ClipSetup {
  VisionConfig config;
  Json variable_changes = Json::object();
  std::filesystem::path maze_files_dir;
  // read_maze is sent once Vision has had this many frames, for each number in the list. Vision refuses read_maze
  // before its first frame (IF-07 no_frame), so 0 counts as 1.
  std::vector<int> read_maze_after_frames;
  // False: EditMonitor runs in the loop, so a clip gives the same result on the fakes' virtual clock as on the real
  // one.
  bool is_edit_monitor_threaded = false;
};

struct TimedMessage {
  double t_s = 0.0;  // laptop time of the publish
  std::string topic;
  Json message;           // with its seq
  std::size_t frame = 0;  // the frame of the last vision/ball so far: for a vision/event, the frame it was found in
};

struct ClipPlayback {
  double start_s = 0.0;                // laptop time at which the first frame arrived
  std::vector<double> frame_times_s;   // the time of every frame from the first one, as recorded
  std::vector<TimedMessage> messages;  // what Vision published, in order

  // Laptop time at which a frame arrived.
  [[nodiscard]] double arrival_s(std::size_t frame) const { return start_s + frame_times_s.at(frame); }

  [[nodiscard]] std::vector<TimedMessage> of(std::string_view topic) const;
};

// Plays the clip through VisionNode on the loop of the program (the real one in run_test). Throws ClipReadError or
// std::runtime_error when the clip cannot be read.
ClipPlayback play_clip(const std::filesystem::path& clip_dir, const ClipSetup& setup);

// The ball was detected in the frame of this vision/ball: visible, not predicted, with a measurement.
bool is_measured(const Json& ball);

}  // namespace ondos::vision::requirement_tests
