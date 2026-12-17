// Mazes for the MazeGrid and planning tests, made from the example maze file of shared/interfaces/examples.
#pragma once

#include <filesystem>
#include <fstream>
#include <iterator>
#include <random>
#include <string>
#include <system_error>

#include "ondos/json.h"
#include "ondos/maze_grid.h"

namespace ondos::maze_test {

inline std::filesystem::path example_path() {
  return std::filesystem::path(ONDOS_INTERFACES_DIR) / "examples" / "maze_file.json";
}

// 2 x 2 cells of 40 mm centred on the board origin; start (0, 0), exit (0, 1); one wall between the two front cells.
inline Json example_fields() {
  std::ifstream input(example_path(), std::ios::binary);
  return Json::parse(input);
}

// The example maze file with some fields replaced, e.g. {{"rows", 3}}.
inline Json changed_fields(const Json& changes) {
  Json fields = example_fields();
  fields.update(changes);
  return fields;
}

inline MazeGrid changed_example(const Json& changes) { return MazeGrid::from_json(changed_fields(changes)); }

// 3 x 3 cells without inner walls; exit in the front right cell (0, 2), start in the far left cell (2, 0).
inline Json open_room_fields() {
  return changed_fields({{"rows", 3},
                         {"cols", 3},
                         {"origin_x_mm", -60.0},
                         {"origin_y_mm", -60.0},
                         {"walls", {{12, 4, 6}, {8, 0, 2}, {9, 1, 3}}},
                         {"start_cell", {{"row", 2}, {"col", 0}}},
                         {"exit_cell", {{"row", 0}, {"col", 2}}},
                         {"exit_x_mm", 40.0},
                         {"exit_y_mm", -40.0}});
}

inline std::string read_bytes(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

// A file name in the temporary folder of the system, removed again when the object goes away. The name has a random
// part that is different in every run, so two runs of the test program at once (Debug and Release, two worktrees) do
// not write the same file.
class TemporaryFile {
 public:
  explicit TemporaryFile(const std::string& name)
      : path_(std::filesystem::temp_directory_path() /
              ("ondos_maze_" + std::to_string(std::random_device{}()) + "_" + name)) {}
  ~TemporaryFile() {
    std::error_code ignored;
    std::filesystem::remove(path_, ignored);
  }
  TemporaryFile(const TemporaryFile&) = delete;
  TemporaryFile& operator=(const TemporaryFile&) = delete;

  [[nodiscard]] const std::filesystem::path& path() const { return path_; }

 private:
  std::filesystem::path path_;
};

}  // namespace ondos::maze_test
