// MazeScanPath of C · Vision: the one scan path of read_maze and of the automatic rescan (section 5.5: "same scan and
// same checks"; vision/maze_scan_path.py).
//
// It runs over a few frames: level check, a scan on this frame, a scan on the next one, the two must agree, then the
// match with the maze files and the maze_id. VisionNode starts it, feeds it frames and publishes the outcome
// (vision/maze, plan/distance_map); the edit state flow (#305) sets vision/edit_state from it.
//
// ASSUMPTION (#48): not in the C.5 table; the steps are agreed in #48 and #50.
//
// Target selection (IF-04, #375): with a selected target the scan does not need the exit marker, and the scan decides
// which target stays (ScanOutcome::target_cell):
// - the marker is found in the selected cell: the exit marker is the target again (#308);
// - the target is the start cell of the maze: it is dropped, so the exit marker is the target again, and without a
//   visible marker the scan fails with exit_hidden.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <opencv2/core.hpp>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/maze_reader.h"

namespace ondos::vision {

inline constexpr std::string_view kNoMazeMatch = "none";  // vision/status maze_match when no file matches (IF-04)
constexpr int kScansToAgree = 2;                          // IF-04: "two scans in a row agree"
// ASSUMPTION (#52): IF-04 marks "the differing walls" of a scan that differs from "the matching file", but does not
// say which file that is. It is the file with the same grid and exit cell and the fewest differing inner walls, when
// they are at most this many; a layout farther from every file is another maze, not a changed one. STARTING VALUE.
constexpr std::size_t kMaxMarkedDifferences = 6;

// An inner edge whose wall differs, named once by the cell below or left of it and its side (N or E).
struct DifferingWall {
  Cell cell;
  msg::WallSide side = msg::WallSide::kN;

  friend bool operator==(const DifferingWall& a, const DifferingWall& b) { return a.cell == b.cell && a.side == b.side; }
};

// The end of a scan: a maze to publish, or the reason why there is none (an edit_state reason, IF-04).
struct ScanOutcome {
  std::optional<MazeGrid> maze;
  std::optional<msg::MazeSource> source;
  std::string maze_match = std::string(kNoMazeMatch);
  std::optional<msg::EditReason> reason;
  std::vector<DifferingWall> differing_walls;  // against the nearest maze file, for vision/image (#52)
  std::optional<Cell> target_cell;             // the target from now on; empty = the exit marker
  bool is_exit_marker_found = false;           // of a valid scan; without it the exit fields of maze give the target
};

// Takes two scans on consecutive frames, checks that they agree and gives the maze its id.
class MazeScanPath {
 public:
  using Clock = std::function<double()>;  // laptop time in s (Unix time), for the maze_id of a scan

  // maze_files_dir: the maze files a scan is matched with (shared/mazes/ in the Vision program).
  MazeScanPath(MazeReader reader, std::function<bool()> is_plate_level, std::filesystem::path maze_files_dir,
               Clock clock);

  [[nodiscard]] bool is_running() const;
  // The last maze this path gave out; a new scan with the same layout keeps its maze_id.
  [[nodiscard]] std::optional<MazeGrid> current_maze() const;

  // Begin a scan; the maze files are read again, so a new file counts from the next scan on.
  void start();
  // End a running scan without an outcome (a hand came back; the edit flow starts a new scan later).
  void cancel();
  // Use one frame of a running scan; the outcome once the scan has ended, else nothing. target_cell is the selected
  // target; empty = the exit marker.
  std::optional<ScanOutcome> feed(const cv::Mat& frame, std::optional<Cell> target_cell = std::nullopt);

 private:
  // A maze and whether its exit fields come from the exit marker or, without one, from the selected target.
  struct ScannedMaze {
    MazeGrid maze;
    bool is_exit_marker_found = false;
  };

  // The same walls and, when both saw the exit marker, the same exit cell. The target may change between two scans.
  static bool is_same_maze(const ScannedMaze& first, const ScannedMaze& second);
  ScanOutcome failed(std::optional<msg::EditReason> reason, std::optional<Cell> target_cell);
  ScanOutcome succeeded(const ScannedMaze& scan, std::optional<Cell> target_cell);
  // The current maze_id for the same layout, else a new one that was never given out (IF-04: immutable).
  std::string scan_maze_id(const ScannedMaze& scan) const;

  MazeReader reader_;
  std::function<bool()> is_plate_level_;
  std::filesystem::path maze_files_dir_;
  Clock clock_;
  bool is_running_ = false;
  std::vector<ScannedMaze> scans_;
  std::vector<MazeGrid> maze_files_;
  std::optional<ScannedMaze> current_maze_;
  std::set<std::string> issued_ids_;
};

// The differing walls against the nearest maze file with the same grid and exit cell (any exit cell for a scan without
// the exit marker); none when no file is near enough (kMaxMarkedDifferences).
std::vector<DifferingWall> nearest_file_differences(const MazeGrid& scan, const std::vector<MazeGrid>& files,
                                                    bool is_exit_marker_found = true);

// The inner edges with a wall in one maze and none in the other (the grids must be the same).
std::vector<DifferingWall> differing_walls(const MazeGrid& first, const MazeGrid& second);

// The valid maze files of a folder, in the order of their paths, and one warning for the log per file that was
// skipped because it cannot be loaded or is not a valid maze. A missing folder has no files.
struct MazeFiles {
  std::vector<MazeGrid> mazes;
  std::vector<std::string> warnings;
};
MazeFiles load_maze_files(const std::filesystem::path& maze_files_dir);

}  // namespace ondos::vision
