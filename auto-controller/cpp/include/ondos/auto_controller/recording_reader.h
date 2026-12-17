// IF-09 JSONL recording reader converting recorded streams into causally joined training rows (D.5, D-R6).
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/board_point.h"
#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/recording.h"

namespace ondos::auto_controller {

// Canonical exclusion keys counted in RecordingStats::excluded.
const std::vector<std::string_view>& exclusion_reasons();

// Single training sample joined causally from a recorded vision/ball message.
struct TrainingRow {
  // Provenance and Recorder timestamps (t_recv_s).
  std::string game_id;
  std::string maze_id;
  std::optional<Cell> target_cell;
  msg::Mode mode = msg::Mode::kGlove;
  std::int64_t ball_seq = 0;
  std::int64_t route_ball_seq = 0;
  double t_recv_s = 0.0;
  double t_game_state_s = 0.0;
  double t_platform_state_s = 0.0;
  double t_maze_s = 0.0;
  double t_distance_map_s = 0.0;
  double t_route_s = 0.0;

  // Observation fields (D4 units).
  double x_mm = 0.0;
  double y_mm = 0.0;
  double vx_mm_s = 0.0;
  double vy_mm_s = 0.0;
  bool is_predicted = false;
  bool is_on_exit = false;
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
  std::vector<BoardPoint> target_points_mm;
  std::optional<int> distance_to_exit_cells;
  std::optional<Cell> ball_cell;

  // Maze snapshot summary.
  int maze_rows = 0;
  int maze_cols = 0;
  double cell_size_mm = 0.0;

  // Label fields (IF-09: applied tilt from platform/state, never raw glove tilt).
  double applied_tilt_x_deg = 0.0;
  double applied_tilt_y_deg = 0.0;
  msg::PlatformSource source = msg::PlatformSource::kNone;

  // Episode boundary and prior command fields for ObservationBuilder previous_action.
  std::optional<double> prev_command_x_deg;
  std::optional<double> prev_command_y_deg;
  bool is_episode_start = false;

  // Freshness and imitation flags (IF-09).
  double platform_age_ms = 0.0;
  double game_state_age_ms = 0.0;
  double route_age_ms = 0.0;
  bool is_platform_stale = false;
  bool is_usable_for_imitation = false;
};

struct RecordingStats {
  int total_lines = 0;
  int ball_samples = 0;
  int kept_rows = 0;
  int stale_platform_marked = 0;
  int imitation_rows = 0;
  std::map<std::string, int> excluded;
  std::vector<std::string> maze_ids;
};

struct LoadedRecording {
  std::filesystem::path path;
  RecordingHeader header;
  std::vector<TrainingRow> rows;
  std::vector<TrainingRow> all_rows;
  RecordingStats stats;
};

// Reads IF-09 JSONL recordings (skipping invalid body lines under invalid_message while throwing
// on a missing or malformed header) and joins valid samples without future, cross-maze, or cross-target leakage.
class RecordingReader {
 public:
  explicit RecordingReader(bool validate_messages = true);

  LoadedRecording load(const std::filesystem::path& path);

  [[nodiscard]] std::vector<TrainingRow> training_rows(bool include_stale_platform = false,
                                                       bool for_imitation = false) const;

  std::vector<TrainingRow> training_rows(const std::filesystem::path& path,
                                         bool include_stale_platform = false,
                                         bool for_imitation = false);

  [[nodiscard]] std::vector<TrainingRow> imitation_rows() const;
  std::vector<TrainingRow> imitation_rows(const std::filesystem::path& path);

 private:
  bool validate_messages_ = true;
  std::optional<LoadedRecording> loaded_;

  [[nodiscard]] const LoadedRecording& require_loaded() const;
};

}  // namespace ondos::auto_controller
