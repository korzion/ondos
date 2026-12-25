// The command line of the Vision program (vision/__main__.py):
//
//   vision                         USB camera (camera_index of the configuration file)
//   vision --camera N              USB camera N instead, for this run
//   vision --clip DIR              play a recorded clip folder instead of the camera
//   vision --record DIR            also save every frame and its arrival time to DIR
//
// --show, --side-by-side and --save-view come with the overlay (#306).
#pragma once

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace ondos::vision {

struct CommandLine {
  std::filesystem::path config_file;
  std::optional<std::filesystem::path> variables_file;  // bus fix 3: Vision's own values; none = defaults, no save
  // ASSUMPTION (#270): camera_index is set at start (C.7); --camera overrides the file for one run, like the bridge's
  // --port, so that the launcher can pass it without editing the file.
  std::optional<int> camera_index;
  std::optional<std::filesystem::path> clip_dir;
  std::optional<std::filesystem::path> record_dir;
  // ASSUMPTION (#300): Python found shared/mazes/ next to its package; a C++ program has no package, so the folder is
  // an option with that folder as its default.
  std::filesystem::path maze_files_dir;
  std::string host;  // empty = the station broker of shared/interfaces/constants.json
  int port = 0;      // 0 = the station broker TCP port
  bool is_help = false;
};

// Where the files are when no option names them (main() passes the folders of the source tree).
struct CommandLineDefaults {
  std::filesystem::path config_file;
  std::filesystem::path maze_files_dir;
};

// Reads the options after the program name. Throws std::invalid_argument for an unknown option, a missing value, a
// camera index that is not a whole number 0 or more, or a port outside 1-65535.
CommandLine parse_command_line(const std::vector<std::string>& arguments, const CommandLineDefaults& defaults);

// The camera of this run: --camera, else the configuration file's.
[[nodiscard]] int camera_index_of(const CommandLine& command_line, int config_camera_index);

[[nodiscard]] std::string usage_text();

}  // namespace ondos::vision
