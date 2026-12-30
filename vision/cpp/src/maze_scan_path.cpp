#include "ondos/vision/maze_scan_path.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <exception>
#include <iostream>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include "maze_copy.h"

namespace ondos::vision {
namespace {

constexpr const char* kScanIdPrefix = "scan-";  // IF-04: maze_id "from the maze file, or scan-<time>"
constexpr const char* kScanIdTimeFormat = "%Y%m%d-%H%M%S";  // ASSUMPTION (#48): the same form as game_id (D4)
constexpr int kFirstIdSuffix = 2;  // scan-<time>-2, -3 ... when a new layout comes in the same second
constexpr std::size_t kTimeTextSize = 32;
constexpr const char* kMazeFileExtension = ".json";

// Each inner edge once: the N side of a cell (not on the last row) and its E side (not on the last column).
struct InnerEdgeSide {
  msg::WallSide side;
  std::uint8_t wall_flag;
  int row_step;
  int col_step;
};
constexpr std::array<InnerEdgeSide, 2> kInnerEdgeSides{{
    {msg::WallSide::kN, kWallNorth, 1, 0},
    {msg::WallSide::kE, kWallEast, 0, 1},
}};

// The local time of a Unix time as time.strftime(kScanIdTimeFormat, time.localtime(t_s)) gives it.
std::string local_time_text(double t_s) {
  const auto time = static_cast<std::time_t>(std::floor(t_s));
  std::tm local{};
#ifdef _WIN32
  localtime_s(&local, &time);
#else
  localtime_r(&time, &local);
#endif
  std::array<char, kTimeTextSize> text{};
  return std::string(text.data(), std::strftime(text.data(), text.size(), kScanIdTimeFormat, &local));
}

bool has_same_grid(const MazeGrid& first, const MazeGrid& second) {
  return first.rows() == second.rows() && first.cols() == second.cols() &&
         first.cell_size_mm() == second.cell_size_mm() && first.origin_mm().x_mm == second.origin_mm().x_mm &&
         first.origin_mm().y_mm == second.origin_mm().y_mm;
}

void log_warning(const std::string& text) { std::cerr << "maze-scan: " << text << std::endl; }

}  // namespace

MazeScanPath::MazeScanPath(MazeReader reader, std::function<bool()> is_plate_level,
                           std::filesystem::path maze_files_dir, Clock clock)
    : reader_(std::move(reader)),
      is_plate_level_(std::move(is_plate_level)),
      maze_files_dir_(std::move(maze_files_dir)),
      clock_(std::move(clock)) {}

bool MazeScanPath::is_running() const { return is_running_; }

std::optional<MazeGrid> MazeScanPath::current_maze() const {
  return current_maze_ ? std::optional<MazeGrid>(current_maze_->maze) : std::nullopt;
}

void MazeScanPath::start() {
  MazeFiles files = load_maze_files(maze_files_dir_);
  for (const std::string& warning : files.warnings) {
    log_warning(warning);
  }
  maze_files_ = std::move(files.mazes);
  scans_.clear();
  is_running_ = true;
}

void MazeScanPath::cancel() {
  is_running_ = false;
  scans_.clear();
}

std::optional<ScanOutcome> MazeScanPath::feed(const cv::Mat& frame, std::optional<Cell> target_cell) {
  if (!is_running_) {
    return std::nullopt;
  }
  if (scans_.empty() && !is_plate_level_()) {
    return failed(msg::EditReason::kPlateNotLevel, target_cell);
  }
  std::optional<MazeGrid> scan = reader_.scan(frame, target_cell);
  if (!scan) {
    return failed(reader_.last_failure_reason(), target_cell);
  }
  scans_.push_back({std::move(*scan), reader_.is_exit_marker_found()});
  if (scans_.size() < static_cast<std::size_t>(kScansToAgree)) {
    return std::nullopt;
  }
  if (!is_same_maze(scans_.front(), scans_.back())) {
    return failed(msg::EditReason::kScanDiffers, target_cell);
  }
  return succeeded(scans_.back(), target_cell);
}

bool MazeScanPath::is_same_maze(const ScannedMaze& first, const ScannedMaze& second) {
  const bool is_exit_known = first.is_exit_marker_found && second.is_exit_marker_found;
  return is_exit_known ? is_same_layout(first.maze, second.maze) : is_same_walls(first.maze, second.maze);
}

ScanOutcome MazeScanPath::failed(std::optional<msg::EditReason> reason, std::optional<Cell> target_cell) {
  is_running_ = false;
  log_warning("maze scan failed: " + (reason ? std::string(to_string(*reason)) : std::string("no reason")));
  ScanOutcome outcome;
  outcome.reason = reason;
  outcome.target_cell = target_cell;
  return outcome;
}

ScanOutcome MazeScanPath::succeeded(const ScannedMaze& scan, std::optional<Cell> target_cell) {
  is_running_ = false;
  ScanOutcome outcome;
  std::optional<MazeGrid> matched = reader_.match(scan.maze, maze_files_, scan.is_exit_marker_found);
  // Only a maze file has a start cell.
  const bool is_target_on_start = target_cell && matched && matched->start_cell() == target_cell;
  if (is_target_on_start && !scan.is_exit_marker_found) {
    // Not `return failed(...)`: with two different return values gcc 13 gives a false -Wmaybe-uninitialized in Release.
    outcome = failed(msg::EditReason::kExitHidden, std::nullopt);
    return outcome;
  }
  const bool is_target_on_marker = scan.is_exit_marker_found && target_cell == scan.maze.exit_cell();
  outcome.target_cell = is_target_on_start || is_target_on_marker ? std::nullopt : target_cell;
  outcome.is_exit_marker_found = scan.is_exit_marker_found;
  if (matched) {
    outcome.source = msg::MazeSource::kFileChecked;
    outcome.maze_match = matched->maze_id();
    outcome.maze = std::move(matched);
  } else {
    outcome.source = msg::MazeSource::kScan;
    outcome.maze = with_field(scan.maze, "maze_id", scan_maze_id(scan));
    outcome.differing_walls = nearest_file_differences(scan.maze, maze_files_, scan.is_exit_marker_found);
  }
  current_maze_ = ScannedMaze{*outcome.maze, scan.is_exit_marker_found};
  issued_ids_.insert(outcome.maze->maze_id());
  return outcome;
}

std::string MazeScanPath::scan_maze_id(const ScannedMaze& scan) const {
  if (current_maze_ && is_same_maze(*current_maze_, scan)) {
    return current_maze_->maze.maze_id();
  }
  const std::string base_id = kScanIdPrefix + local_time_text(clock_());
  std::string maze_id = base_id;
  for (int suffix = kFirstIdSuffix; issued_ids_.count(maze_id) > 0; ++suffix) {
    maze_id = base_id + "-" + std::to_string(suffix);
  }
  return maze_id;
}

std::vector<DifferingWall> nearest_file_differences(const MazeGrid& scan, const std::vector<MazeGrid>& files,
                                                    bool is_exit_marker_found) {
  std::optional<std::vector<DifferingWall>> nearest;
  for (const MazeGrid& maze_file : files) {
    const bool is_same_exit = !is_exit_marker_found || scan.exit_cell() == maze_file.exit_cell();
    if (!is_same_exit || !has_same_grid(scan, maze_file)) {
      continue;
    }
    std::vector<DifferingWall> differences = differing_walls(scan, maze_file);
    // The first of equally near files, as Python's min().
    if (!nearest || differences.size() < nearest->size()) {
      nearest = std::move(differences);
    }
  }
  if (!nearest || nearest->size() > kMaxMarkedDifferences) {
    return {};
  }
  return *nearest;
}

std::vector<DifferingWall> differing_walls(const MazeGrid& first, const MazeGrid& second) {
  std::vector<DifferingWall> differences;
  for (int row = 0; row < first.rows(); ++row) {
    for (int col = 0; col < first.cols(); ++col) {
      for (const InnerEdgeSide& edge : kInnerEdgeSides) {
        const bool is_inner = row + edge.row_step < first.rows() && col + edge.col_step < first.cols();
        const Cell cell{row, col};
        if (is_inner && ((first.walls(cell) ^ second.walls(cell)) & edge.wall_flag) != 0) {
          differences.push_back({cell, edge.side});
        }
      }
    }
  }
  return differences;
}

MazeFiles load_maze_files(const std::filesystem::path& maze_files_dir) {
  std::vector<std::filesystem::path> paths;
  std::error_code error;
  for (std::filesystem::directory_iterator entry(maze_files_dir, error), end; !error && entry != end;
       entry.increment(error)) {
    if (entry->path().extension() == kMazeFileExtension) {
      paths.push_back(entry->path());
    }
  }
  std::sort(paths.begin(), paths.end());
  MazeFiles files;
  for (const std::filesystem::path& path : paths) {
    try {
      MazeGrid maze = MazeGrid::load(path);
      if (!maze.validate()) {
        files.warnings.push_back("maze file " + path.u8string() + " skipped: not a valid maze");
        continue;
      }
      files.mazes.push_back(std::move(maze));
    } catch (const std::exception& load_error) {
      files.warnings.push_back("maze file " + path.u8string() + " skipped: " + load_error.what());
    }
  }
  return files;
}

}  // namespace ondos::vision
