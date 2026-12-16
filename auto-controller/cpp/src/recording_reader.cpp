#include "ondos/auto_controller/recording_reader.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <limits>
#include <stdexcept>
#include <tuple>
#include <utility>

#include "ondos/generated/topics.h"
#include "ondos/message.h"
#include "ondos/topic_info.h"

namespace ondos::auto_controller {
namespace {

constexpr double kMsPerS = 1000.0;
constexpr std::size_t kMaxCommandHistory = 64;

constexpr std::string_view kReasonReplay = "replay";
constexpr std::string_view kReasonInvalidMessage = "invalid_message";
constexpr std::string_view kReasonMissingGameState = "missing_game_state";
constexpr std::string_view kReasonStaleGameState = "stale_game_state";
constexpr std::string_view kReasonNotPlaying = "not_playing";
constexpr std::string_view kReasonBallNotVisible = "ball_not_visible";
constexpr std::string_view kReasonInvalidBall = "invalid_ball";
constexpr std::string_view kReasonMissingMaze = "missing_maze";
constexpr std::string_view kReasonMissingDistanceMap = "missing_distance_map";
constexpr std::string_view kReasonMissingRoute = "missing_route";
constexpr std::string_view kReasonMazeMismatch = "maze_mismatch";
constexpr std::string_view kReasonTargetMismatch = "target_mismatch";
constexpr std::string_view kReasonInvalidRoute = "invalid_route";
constexpr std::string_view kReasonStaleRoute = "stale_route";
constexpr std::string_view kReasonRouteMismatch = "route_mismatch";
constexpr std::string_view kReasonMissingPlatformState = "missing_platform_state";
constexpr std::string_view kReasonPlatformFaultOrEstop = "platform_fault_or_estop";
constexpr std::string_view kReasonInvalidPlatformState = "invalid_platform_state";
constexpr std::string_view kReasonStalePlatformState = "stale_platform_state";

constexpr char kWriterField[] = "writer";
constexpr char kTargetCellField[] = "target_cell";
constexpr char kRowField[] = "row";
constexpr char kColField[] = "col";

struct CleanLine {
  double t_recv_s = 0.0;
  std::size_t line_index = 0;
  std::string topic;
  Json message;
  std::int64_t envelope_seq = 0;
};

struct SnapshotEntry {
  double t_recv_s = 0.0;
  std::optional<Cell> target_cell;
};

struct GameSnapshot : SnapshotEntry {
  msg::GameState msg;
};

struct PlatformSnapshot : SnapshotEntry {
  msg::PlatformState msg;
};

struct MazeSnapshot : SnapshotEntry {
  msg::VisionMaze msg;
};

struct DistanceMapSnapshot : SnapshotEntry {
  msg::PlanDistanceMap msg;
};

struct RouteCandidate {
  double t_recv_s = 0.0;
  msg::PlanRoute msg;
  std::optional<Cell> target_cell;
};

struct Snapshots {
  std::optional<GameSnapshot> game_state;
  std::optional<PlatformSnapshot> platform_state;
  std::optional<MazeSnapshot> maze;
  std::optional<DistanceMapSnapshot> distance_map;
  std::optional<RouteCandidate> latest_route;
};

struct RecordedCommand {
  std::string maze_id;
  std::optional<Cell> target_cell;
  std::int64_t ball_seq = 0;
  double tilt_x_deg = 0.0;
  double tilt_y_deg = 0.0;
};

struct EpisodeKey {
  std::string game_id;
  std::string maze_id;
  std::optional<Cell> target_cell;
  msg::Mode mode = msg::Mode::kGlove;

  bool operator==(const EpisodeKey& other) const {
    return game_id == other.game_id && maze_id == other.maze_id &&
           target_cell == other.target_cell && mode == other.mode;
  }
  bool operator!=(const EpisodeKey& other) const { return !(*this == other); }
};

class EpisodeTracker {
 public:
  void reset_episode() {
    episode_broken_ = true;
    command_history_.clear();
  }

  void record_kept(const EpisodeKey& key) {
    episode_broken_ = false;
    last_episode_key_ = key;
  }

  [[nodiscard]] bool is_episode_start(const EpisodeKey& key) const {
    return episode_broken_ || (last_episode_key_.has_value() && key != *last_episode_key_);
  }

  void push_command(RecordedCommand cmd) {
    if (command_history_.size() >= kMaxCommandHistory) {
      command_history_.pop_front();
    }
    command_history_.push_back(std::move(cmd));
  }

  [[nodiscard]] std::pair<std::optional<double>, std::optional<double>> previous_command(
      const std::string& maze_id, const std::optional<Cell>& target_cell, std::int64_t ball_seq) const {
    // Require cmd.ball_seq < ball_seq so reordered fixture commands never leak the current label.
    for (auto it = command_history_.rbegin(); it != command_history_.rend(); ++it) {
      if (it->maze_id == maze_id && it->target_cell == target_cell && it->ball_seq < ball_seq) {
        return {it->tilt_x_deg, it->tilt_y_deg};
      }
    }
    return {std::nullopt, std::nullopt};
  }

 private:
  bool episode_broken_ = true;
  std::optional<EpisodeKey> last_episode_key_;
  std::deque<RecordedCommand> command_history_;
};

std::map<std::string, int> initial_excluded_counts() {
  std::map<std::string, int> counts;
  for (std::string_view reason : exclusion_reasons()) {
    counts.emplace(std::string(reason), 0);
  }
  return counts;
}

bool is_replay_message(const Json& msg) {
  if (!msg.is_object()) {
    return false;
  }
  const auto it = msg.find(kWriterField);
  return it != msg.end() && it->is_string() &&
         it->get<std::string>() == msg::to_string(msg::Writer::kReplay);
}

bool validate_topic_payload(std::string_view topic, const Json& msg) {
  const TopicInfo* info = find_topic(topic);
  if (info == nullptr) {
    return true;  // Ignore unrecognized future topics without discarding the recording stream.
  }
  if (info->payload == Payload::Bool) {
    return msg.is_boolean();
  }
  if (info->payload != Payload::Json) {
    return true;
  }
  Json copy = msg;
  CheckLog log;
  return check_message(topic, copy, log);
}

// Extracts an optional Cell from msg[field]. Returns false only if present, non-null, and malformed.
bool extract_optional_cell(const Json& msg, const char* field, std::optional<Cell>& out) {
  out.reset();
  if (!msg.is_object()) {
    return false;
  }
  const auto it = msg.find(field);
  if (it == msg.end() || it->is_null()) {
    return true;
  }
  if (!it->is_object()) {
    return false;
  }
  const auto row_it = it->find(kRowField);
  const auto col_it = it->find(kColField);
  if (row_it == it->end() || col_it == it->end() || !row_it->is_number_integer() || !col_it->is_number_integer()) {
    return false;
  }
  out = Cell{row_it->get<int>(), col_it->get<int>()};
  return true;
}

template <typename Message>
std::optional<Message> parse_with_optional_target_cell(const Json& raw, bool strip_target_cell,
                                                     std::optional<Cell>& target_cell) {
  if (!extract_optional_cell(raw, kTargetCellField, target_cell)) {
    return std::nullopt;
  }
  CheckLog log;
  if (!strip_target_cell) {
    return parse_message<Message>(raw, log);
  }
  // Remove target_cell before calling shared parse_message when validate_messages is false, so
  // unit tests exercising target_cell selection run even while #268 is not yet in shared/cpp.
  Json copy = raw;
  if (copy.is_object()) {
    copy.erase(kTargetCellField);
  }
  return parse_message<Message>(copy, log);
}

std::vector<CleanLine> filter_and_sort_lines(const std::vector<RecordingLine>& raw_lines, bool validate_messages,
                                             RecordingStats& stats) {
  std::vector<CleanLine> clean_lines;
  clean_lines.reserve(raw_lines.size());

  for (std::size_t i = 0; i < raw_lines.size(); ++i) {
    const RecordingLine& line = raw_lines[i];
    if (!std::isfinite(line.t_recv_s)) {
      stats.excluded[std::string(kReasonInvalidMessage)] += 1;
      continue;
    }
    if (is_replay_message(line.message)) {
      stats.excluded[std::string(kReasonReplay)] += 1;
      continue;
    }
    if (validate_messages && !validate_topic_payload(line.topic, line.message)) {
      stats.excluded[std::string(kReasonInvalidMessage)] += 1;
      continue;
    }
    if (line.topic == topics::kVisionBall && !line.message.is_object()) {
      stats.excluded[std::string(kReasonInvalidMessage)] += 1;
      continue;
    }

    std::int64_t env_seq = 0;
    const TopicInfo* info = find_topic(line.topic);
    if (info != nullptr && info->payload == Payload::Json) {
      CheckLog env_log;
      const auto env = parse_envelope(line.message, env_log);
      if (!env.has_value()) {
        stats.excluded[std::string(kReasonInvalidMessage)] += 1;
        continue;
      }
      env_seq = static_cast<std::int64_t>(env->seq);
    }

    clean_lines.push_back(CleanLine{line.t_recv_s, i, line.topic, line.message, env_seq});
  }

  // Sort strictly by Recorder clock (t_recv_s) to prevent future context leakage.
  std::sort(clean_lines.begin(), clean_lines.end(), [](const CleanLine& a, const CleanLine& b) {
    return std::tie(a.t_recv_s, a.line_index) < std::tie(b.t_recv_s, b.line_index);
  });
  return clean_lines;
}

using RouteIndex = std::map<std::int64_t, std::vector<RouteCandidate>>;

RouteIndex index_routes(const std::vector<CleanLine>& clean_lines, bool validate_messages) {
  RouteIndex by_ball_seq;
  for (const CleanLine& line : clean_lines) {
    if (line.topic != topics::kPlanRoute || !line.message.is_object()) {
      continue;
    }
    std::optional<Cell> target_cell;
    const auto route = parse_with_optional_target_cell<msg::PlanRoute>(line.message, !validate_messages, target_cell);
    if (!route.has_value()) {
      continue;
    }
    by_ball_seq[route->ball_seq].push_back(RouteCandidate{line.t_recv_s, *route, target_cell});
  }
  return by_ball_seq;
}

void update_snapshots(double t_now, const CleanLine* group_begin, const CleanLine* group_end, bool validate_messages,
                      Snapshots& snapshots, EpisodeTracker& tracker) {
  for (const CleanLine* it = group_begin; it != group_end; ++it) {
    const CleanLine& line = *it;
    if (!line.message.is_object() || line.topic == topics::kVisionBall) {
      continue;
    }
    CheckLog log;
    if (line.topic == topics::kGameState) {
      if (const auto parsed = parse_message<msg::GameState>(line.message, log)) {
        if (parsed->state != msg::State::kPlaying) {
          tracker.reset_episode();
        }
        GameSnapshot snap;
        snap.t_recv_s = t_now;
        snap.msg = *parsed;
        snapshots.game_state = std::move(snap);
      }
    } else if (line.topic == topics::kPlatformState) {
      if (const auto parsed = parse_message<msg::PlatformState>(line.message, log)) {
        if (parsed->is_e_stop || parsed->fault != msg::Fault::kNone) {
          tracker.reset_episode();
        }
        PlatformSnapshot snap;
        snap.t_recv_s = t_now;
        snap.msg = *parsed;
        snapshots.platform_state = std::move(snap);
      }
    } else if (line.topic == topics::kVisionMaze) {
      std::optional<Cell> target_cell;
      if (const auto parsed = parse_with_optional_target_cell<msg::VisionMaze>(line.message, !validate_messages,
                                                                               target_cell)) {
        if (snapshots.maze.has_value() &&
            (snapshots.maze->msg.maze_id != parsed->maze_id || snapshots.maze->target_cell != target_cell)) {
          tracker.reset_episode();
        }
        MazeSnapshot snap;
        snap.t_recv_s = t_now;
        snap.target_cell = target_cell;
        snap.msg = *parsed;
        snapshots.maze = std::move(snap);
      }
    } else if (line.topic == topics::kPlanDistanceMap) {
      std::optional<Cell> target_cell;
      if (const auto parsed = parse_with_optional_target_cell<msg::PlanDistanceMap>(line.message, !validate_messages,
                                                                                    target_cell)) {
        DistanceMapSnapshot snap;
        snap.t_recv_s = t_now;
        snap.target_cell = target_cell;
        snap.msg = *parsed;
        snapshots.distance_map = std::move(snap);
      }
    } else if (line.topic == topics::kPlanRoute) {
      std::optional<Cell> target_cell;
      if (const auto parsed = parse_with_optional_target_cell<msg::PlanRoute>(line.message, !validate_messages,
                                                                              target_cell)) {
        snapshots.latest_route = RouteCandidate{t_now, *parsed, target_cell};
      }
    }
  }
}

void update_command_history(const CleanLine* group_begin, const CleanLine* group_end, const Snapshots& snapshots,
                            EpisodeTracker& tracker) {
  const std::optional<Cell> active_target =
      snapshots.maze.has_value() ? snapshots.maze->target_cell : std::nullopt;
  for (const CleanLine* it = group_begin; it != group_end; ++it) {
    const CleanLine& line = *it;
    if (!line.message.is_object()) {
      continue;
    }
    CheckLog log;
    if (line.topic == topics::kAiTargetTilt) {
      if (const auto parsed = parse_message<msg::AiTargetTilt>(line.message, log)) {
        tracker.push_command(RecordedCommand{parsed->maze_id, active_target, parsed->ball_seq,
                                             parsed->target_tilt_x_deg, parsed->target_tilt_y_deg});
      }
    } else if (line.topic == topics::kControlTargetTilt) {
      if (const auto parsed = parse_message<msg::ControlTargetTilt>(line.message, log)) {
        tracker.push_command(RecordedCommand{parsed->maze_id, active_target, parsed->ball_seq,
                                             parsed->target_tilt_x_deg, parsed->target_tilt_y_deg});
      }
    }
  }
}

bool check_game_state(double t_now, const Snapshots& snapshots, double& age_ms, std::string_view& reason) {
  if (!snapshots.game_state.has_value()) {
    reason = kReasonMissingGameState;
    return false;
  }
  const auto& game = *snapshots.game_state;
  age_ms = (t_now - game.t_recv_s) * kMsPerS;
  if (age_ms > static_cast<double>(constants::kGameStateMaxAgeMs)) {
    reason = kReasonStaleGameState;
    return false;
  }
  if (game.msg.state != msg::State::kPlaying) {
    reason = kReasonNotPlaying;
    return false;
  }
  if (!game.msg.maze_id.has_value() || game.msg.maze_id->empty()) {
    reason = kReasonMissingMaze;
    return false;
  }
  return true;
}

bool check_ball(const msg::VisionBall& ball, std::string_view& reason) {
  if (!ball.is_visible) {
    reason = kReasonBallNotVisible;
    return false;
  }
  if (!std::isfinite(ball.x_mm) || !std::isfinite(ball.y_mm) || !std::isfinite(ball.vx_mm_s) ||
      !std::isfinite(ball.vy_mm_s)) {
    reason = kReasonInvalidBall;
    return false;
  }
  return true;
}

const RouteCandidate* select_route(double t_now, std::int64_t ball_seq, const std::string& active_maze_id,
                                   const std::optional<Cell>& active_target_cell, const Snapshots& snapshots,
                                   const RouteIndex& routes_by_ball_seq, double& route_age_ms,
                                   std::string_view& reason) {
  const auto it = routes_by_ball_seq.find(ball_seq);
  if (it == routes_by_ball_seq.end() || it->second.empty()) {
    if (!snapshots.latest_route.has_value()) {
      reason = kReasonMissingRoute;
      return nullptr;
    }
    if (snapshots.latest_route->msg.maze_id != active_maze_id) {
      reason = kReasonMazeMismatch;
      return nullptr;
    }
    if (snapshots.latest_route->target_cell != active_target_cell) {
      reason = kReasonTargetMismatch;
      return nullptr;
    }
    reason = kReasonRouteMismatch;
    return nullptr;
  }

  const auto& candidates = it->second;
  const auto best = std::min_element(candidates.begin(), candidates.end(),
                                     [t_now](const RouteCandidate& a, const RouteCandidate& b) {
                                       return std::abs(a.t_recv_s - t_now) < std::abs(b.t_recv_s - t_now);
                                     });
  if (best->msg.maze_id != active_maze_id) {
    reason = kReasonMazeMismatch;
    return nullptr;
  }
  if (best->target_cell != active_target_cell) {
    reason = kReasonTargetMismatch;
    return nullptr;
  }
  if (best->msg.status != msg::RouteStatus::kValid || best->msg.target_points_mm.empty()) {
    reason = kReasonInvalidRoute;
    return nullptr;
  }
  route_age_ms = std::abs(best->t_recv_s - t_now) * kMsPerS;
  if (route_age_ms > static_cast<double>(constants::kControllerInputMaxAgeMs)) {
    reason = kReasonStaleRoute;
    return nullptr;
  }
  return &(*best);
}

struct PlanContext {
  const MazeSnapshot* maze = nullptr;
  const DistanceMapSnapshot* distance_map = nullptr;
  const RouteCandidate* route = nullptr;
  double route_age_ms = 0.0;
};

bool check_planning(double t_now, std::int64_t ball_seq, const std::string& active_maze_id, const Snapshots& snapshots,
                    const RouteIndex& routes_by_ball_seq, PlanContext& out, std::string_view& reason) {
  if (!snapshots.maze.has_value()) {
    reason = kReasonMissingMaze;
    return false;
  }
  if (!snapshots.distance_map.has_value()) {
    reason = kReasonMissingDistanceMap;
    return false;
  }
  const MazeSnapshot& maze = *snapshots.maze;
  const DistanceMapSnapshot& dmap = *snapshots.distance_map;
  if (maze.msg.maze_id != active_maze_id || dmap.msg.maze_id != active_maze_id) {
    reason = kReasonMazeMismatch;
    return false;
  }
  if (maze.target_cell != dmap.target_cell) {
    reason = kReasonTargetMismatch;
    return false;
  }
  double route_age_ms = 0.0;
  const RouteCandidate* route =
      select_route(t_now, ball_seq, active_maze_id, maze.target_cell, snapshots, routes_by_ball_seq, route_age_ms, reason);
  if (route == nullptr) {
    return false;
  }
  out = PlanContext{&maze, &dmap, route, route_age_ms};
  return true;
}

bool check_platform(double t_now, const Snapshots& snapshots, double& age_ms, std::string_view& reason) {
  if (!snapshots.platform_state.has_value()) {
    reason = kReasonMissingPlatformState;
    return false;
  }
  const PlatformSnapshot& plat = *snapshots.platform_state;
  if (plat.msg.is_e_stop || plat.msg.fault != msg::Fault::kNone) {
    reason = kReasonPlatformFaultOrEstop;
    return false;
  }
  if (!std::isfinite(plat.msg.tilt_x_deg) || !std::isfinite(plat.msg.tilt_y_deg) ||
      !std::isfinite(plat.msg.applied_tilt_x_deg) || !std::isfinite(plat.msg.applied_tilt_y_deg)) {
    reason = kReasonInvalidPlatformState;
    return false;
  }
  age_ms = (t_now - plat.t_recv_s) * kMsPerS;
  return true;
}

TrainingRow make_training_row(double t_now, std::int64_t ball_seq, const msg::VisionBall& ball,
                              const GameSnapshot& game, double game_age_ms, const PlanContext& plan,
                              const PlatformSnapshot& plat, double platform_age_ms, const RecordingHeader& header,
                              const EpisodeTracker& tracker) {
  const std::string game_id = (game.msg.game_id.has_value() && !game.msg.game_id->empty()) ? *game.msg.game_id : header.game_id;
  const std::string& maze_id = *game.msg.maze_id;
  const EpisodeKey key{game_id, maze_id, plan.maze->target_cell, game.msg.mode};
  const bool episode_start = tracker.is_episode_start(key);
  const auto [prev_x, prev_y] =
      episode_start ? std::pair<std::optional<double>, std::optional<double>>{std::nullopt, std::nullopt}
                    : tracker.previous_command(maze_id, plan.maze->target_cell, ball_seq);
  const bool is_platform_stale = platform_age_ms > static_cast<double>(constants::kControllerInputMaxAgeMs);
  const bool is_imitation = !is_platform_stale && plat.msg.source != msg::PlatformSource::kNone;

  TrainingRow row;
  row.game_id = game_id;
  row.maze_id = maze_id;
  row.target_cell = plan.maze->target_cell;
  row.mode = game.msg.mode;
  row.ball_seq = ball_seq;
  row.route_ball_seq = plan.route->msg.ball_seq;
  row.t_recv_s = t_now;
  row.t_game_state_s = game.t_recv_s;
  row.t_platform_state_s = plat.t_recv_s;
  row.t_maze_s = plan.maze->t_recv_s;
  row.t_distance_map_s = plan.distance_map->t_recv_s;
  row.t_route_s = plan.route->t_recv_s;
  row.x_mm = ball.x_mm;
  row.y_mm = ball.y_mm;
  row.vx_mm_s = ball.vx_mm_s;
  row.vy_mm_s = ball.vy_mm_s;
  row.is_predicted = ball.is_predicted;
  row.is_on_exit = ball.is_on_exit;
  row.tilt_x_deg = plat.msg.tilt_x_deg;
  row.tilt_y_deg = plat.msg.tilt_y_deg;
  row.target_points_mm = plan.route->msg.target_points_mm;
  row.distance_to_exit_cells = plan.route->msg.distance_to_exit_cells;
  row.ball_cell = plan.route->msg.ball_cell;
  row.maze_rows = plan.maze->msg.rows;
  row.maze_cols = plan.maze->msg.cols;
  row.cell_size_mm = plan.maze->msg.cell_size_mm;
  row.applied_tilt_x_deg = plat.msg.applied_tilt_x_deg;
  row.applied_tilt_y_deg = plat.msg.applied_tilt_y_deg;
  row.source = plat.msg.source;
  row.prev_command_x_deg = prev_x;
  row.prev_command_y_deg = prev_y;
  row.is_episode_start = episode_start;
  row.platform_age_ms = platform_age_ms;
  row.game_state_age_ms = game_age_ms;
  row.route_age_ms = plan.route_age_ms;
  row.is_platform_stale = is_platform_stale;
  row.is_usable_for_imitation = is_imitation;
  return row;
}

std::optional<TrainingRow> build_row(double t_now, const CleanLine& ball_line, const Snapshots& snapshots,
                                     const RouteIndex& routes_by_ball_seq, const RecordingHeader& header,
                                     const EpisodeTracker& tracker, std::string_view& reason) {
  double game_age_ms = 0.0;
  if (!check_game_state(t_now, snapshots, game_age_ms, reason)) {
    return std::nullopt;
  }
  CheckLog ball_log;
  const auto ball = parse_message<msg::VisionBall>(ball_line.message, ball_log);
  if (!ball.has_value()) {
    reason = kReasonInvalidBall;
    return std::nullopt;
  }
  if (!check_ball(*ball, reason)) {
    return std::nullopt;
  }
  PlanContext plan;
  if (!check_planning(t_now, ball_line.envelope_seq, *snapshots.game_state->msg.maze_id, snapshots, routes_by_ball_seq,
                      plan, reason)) {
    return std::nullopt;
  }
  double platform_age_ms = 0.0;
  if (!check_platform(t_now, snapshots, platform_age_ms, reason)) {
    return std::nullopt;
  }
  return make_training_row(t_now, ball_line.envelope_seq, *ball, *snapshots.game_state, game_age_ms, plan,
                           *snapshots.platform_state, platform_age_ms, header, tracker);
}

void record_row(TrainingRow row, LoadedRecording& loaded, EpisodeTracker& tracker) {
  loaded.all_rows.push_back(row);
  if (row.is_platform_stale) {
    loaded.stats.stale_platform_marked += 1;
    loaded.stats.excluded[std::string(kReasonStalePlatformState)] += 1;
    tracker.reset_episode();
    return;
  }
  tracker.record_kept(EpisodeKey{row.game_id, row.maze_id, row.target_cell, row.mode});
  if (std::find(loaded.stats.maze_ids.begin(), loaded.stats.maze_ids.end(), row.maze_id) ==
      loaded.stats.maze_ids.end()) {
    loaded.stats.maze_ids.push_back(row.maze_id);
  }
  if (row.is_usable_for_imitation) {
    loaded.stats.imitation_rows += 1;
  }
  loaded.stats.kept_rows += 1;
  loaded.rows.push_back(std::move(row));
}

void process_ball_group(double t_now, const CleanLine* group_begin, const CleanLine* group_end,
                        const Snapshots& snapshots, const RouteIndex& routes_by_ball_seq, LoadedRecording& loaded,
                        EpisodeTracker& tracker) {
  for (const CleanLine* it = group_begin; it != group_end; ++it) {
    if (it->topic != topics::kVisionBall) {
      continue;
    }
    loaded.stats.ball_samples += 1;
    std::string_view reason;
    auto row = build_row(t_now, *it, snapshots, routes_by_ball_seq, loaded.header, tracker, reason);
    if (!row.has_value()) {
      loaded.stats.excluded[std::string(reason)] += 1;
      tracker.reset_episode();
      continue;
    }
    record_row(std::move(*row), loaded, tracker);
  }
}

}  // namespace

const std::vector<std::string_view>& exclusion_reasons() {
  static const std::vector<std::string_view> kReasons = {
      kReasonReplay,
      kReasonInvalidMessage,
      kReasonMissingGameState,
      kReasonStaleGameState,
      kReasonNotPlaying,
      kReasonBallNotVisible,
      kReasonInvalidBall,
      kReasonMissingMaze,
      kReasonMissingDistanceMap,
      kReasonMissingRoute,
      kReasonMazeMismatch,
      kReasonTargetMismatch,
      kReasonInvalidRoute,
      kReasonStaleRoute,
      kReasonRouteMismatch,
      kReasonMissingPlatformState,
      kReasonPlatformFaultOrEstop,
      kReasonInvalidPlatformState,
      kReasonStalePlatformState,
  };
  return kReasons;
}

RecordingReader::RecordingReader(bool validate_messages) : validate_messages_(validate_messages) {}

LoadedRecording RecordingReader::load(const std::filesystem::path& path) {
  const Recording rec = read_recording(path);

  LoadedRecording loaded;
  loaded.path = path;
  loaded.header = rec.header;
  loaded.stats.total_lines = static_cast<int>(rec.lines.size());
  loaded.stats.excluded = initial_excluded_counts();

  const std::vector<CleanLine> clean_lines = filter_and_sort_lines(rec.lines, validate_messages_, loaded.stats);
  const RouteIndex routes_by_ball_seq = index_routes(clean_lines, validate_messages_);

  Snapshots snapshots;
  EpisodeTracker tracker;
  std::size_t idx = 0;
  while (idx < clean_lines.size()) {
    const double t_now = clean_lines[idx].t_recv_s;
    std::size_t end = idx + 1;
    while (end < clean_lines.size() && clean_lines[end].t_recv_s == t_now) {
      ++end;
    }
    const CleanLine* group_begin = clean_lines.data() + idx;
    const CleanLine* group_end = clean_lines.data() + end;
    update_snapshots(t_now, group_begin, group_end, validate_messages_, snapshots, tracker);
    process_ball_group(t_now, group_begin, group_end, snapshots, routes_by_ball_seq, loaded, tracker);
    update_command_history(group_begin, group_end, snapshots, tracker);
    idx = end;
  }

  loaded_ = loaded;
  return loaded;
}

const LoadedRecording& RecordingReader::require_loaded() const {
  if (!loaded_.has_value()) {
    throw std::runtime_error("No recording loaded yet; call load(path) first");
  }
  return *loaded_;
}

std::vector<TrainingRow> RecordingReader::training_rows(bool include_stale_platform, bool for_imitation) const {
  const LoadedRecording& loaded = require_loaded();
  if (for_imitation) {
    std::vector<TrainingRow> out;
    for (const TrainingRow& row : loaded.rows) {
      if (row.is_usable_for_imitation) {
        out.push_back(row);
      }
    }
    return out;
  }
  if (include_stale_platform) {
    return loaded.all_rows;
  }
  return loaded.rows;
}

std::vector<TrainingRow> RecordingReader::training_rows(const std::filesystem::path& path,
                                                        bool include_stale_platform, bool for_imitation) {
  load(path);
  return training_rows(include_stale_platform, for_imitation);
}

std::vector<TrainingRow> RecordingReader::imitation_rows() const { return training_rows(false, true); }

std::vector<TrainingRow> RecordingReader::imitation_rows(const std::filesystem::path& path) {
  return training_rows(path, false, true);
}

}  // namespace ondos::auto_controller
