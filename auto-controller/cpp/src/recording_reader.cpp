#include "ondos/auto_controller/recording_reader.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <deque>
#include <fstream>
#include <initializer_list>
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
constexpr std::size_t kGameIdLength = 15;
constexpr std::size_t kGameIdDashIndex = 8;
constexpr std::size_t kRecordingLineFieldCount = 3;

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

constexpr char kTypeField[] = "type";
constexpr char kHeaderType[] = "header";
constexpr char kFormatVersionField[] = "format_version";
constexpr char kGameIdField[] = "game_id";
constexpr char kMazeIdField[] = "maze_id";
constexpr char kModeField[] = "mode";
constexpr char kStartTimeField[] = "start_time_s";
constexpr char kGitCommitField[] = "git_commit";
constexpr char kReceivedTimeField[] = "t_recv_s";
constexpr char kTopicField[] = "topic";
constexpr char kMsgField[] = "msg";
constexpr char kWriterField[] = "writer";

struct CleanLine {
  double t_recv_s = 0.0;
  std::size_t line_index = 0;
  std::string topic;
  Json message;
  std::int64_t envelope_seq = 0;
};

struct GameSnapshot {
  double t_recv_s = 0.0;
  msg::GameState msg;
};

struct PlatformSnapshot {
  double t_recv_s = 0.0;
  msg::PlatformState msg;
};

struct MazeSnapshot {
  double t_recv_s = 0.0;
  msg::VisionMaze msg;
};

struct DistanceMapSnapshot {
  double t_recv_s = 0.0;
  msg::PlanDistanceMap msg;
};

struct RouteCandidate {
  double t_recv_s = 0.0;
  msg::PlanRoute msg;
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

bool is_blank_line(const std::string& text) {
  return text.find_first_not_of(" \t\r\n") == std::string::npos;
}

bool is_game_id(const std::string& text) {
  if (text.size() != kGameIdLength) {
    return false;
  }
  for (std::size_t i = 0; i < text.size(); ++i) {
    if (i == kGameIdDashIndex) {
      if (text[i] != '-') {
        return false;
      }
    } else if (text[i] < '0' || text[i] > '9') {
      return false;
    }
  }
  return true;
}

[[noreturn]] void fail_header(const std::filesystem::path& path, std::size_t line_number, const std::string& why) {
  throw std::runtime_error(path.u8string() + ":" + std::to_string(line_number) + ": " + why);
}

void reject_extra_header_fields(const std::filesystem::path& path, std::size_t line_number, const Json& object,
                                std::initializer_list<const char*> allowed) {
  for (const auto& field : object.items()) {
    const auto is_allowed = [&field](const char* name) { return field.key() == name; };
    if (std::none_of(allowed.begin(), allowed.end(), is_allowed)) {
      fail_header(path, line_number, "unexpected field \"" + field.key() + "\"");
    }
  }
}

const Json& expect_header_field(const std::filesystem::path& path, std::size_t line_number, const Json& object,
                                const char* name) {
  const auto it = object.find(name);
  if (it == object.end()) {
    fail_header(path, line_number, std::string("missing field \"") + name + "\"");
  }
  return *it;
}

std::string expect_header_string(const std::filesystem::path& path, std::size_t line_number, const Json& object,
                                 const char* name) {
  const Json& value = expect_header_field(path, line_number, object, name);
  if (!value.is_string()) {
    fail_header(path, line_number, std::string("field \"") + name + "\" is not a string");
  }
  return value.get<std::string>();
}

double expect_header_number(const std::filesystem::path& path, std::size_t line_number, const Json& object,
                            const char* name) {
  const Json& value = expect_header_field(path, line_number, object, name);
  if (!value.is_number()) {
    fail_header(path, line_number, std::string("field \"") + name + "\" is not a number");
  }
  return value.get<double>();
}

RecordingHeader parse_header_line(const std::filesystem::path& path, std::size_t line_number, const std::string& text) {
  Json json;
  try {
    json = Json::parse(text);
  } catch (const Json::parse_error& error) {
    fail_header(path, line_number, std::string("invalid JSON header: ") + error.what());
  }
  if (!json.is_object()) {
    fail_header(path, line_number, "first line is not a JSON object");
  }
  const auto type_it = json.find(kTypeField);
  if (type_it == json.end() || !type_it->is_string() || type_it->get<std::string>() != kHeaderType) {
    fail_header(path, line_number, "first line is not a recording header");
  }
  reject_extra_header_fields(path, line_number, json,
                             {kTypeField, kFormatVersionField, kGameIdField, kMazeIdField, kModeField,
                              kStartTimeField, kGitCommitField});

  if (expect_header_number(path, line_number, json, kFormatVersionField) != kRecordingFormatVersion) {
    fail_header(path, line_number, "unsupported format_version");
  }

  RecordingHeader header;
  header.game_id = expect_header_string(path, line_number, json, kGameIdField);
  if (!is_game_id(header.game_id)) {
    fail_header(path, line_number, "game_id is not YYYYMMDD-HHMMSS");
  }
  header.maze_id = expect_header_string(path, line_number, json, kMazeIdField);
  header.mode = expect_header_string(path, line_number, json, kModeField);
  msg::Mode parsed_mode = msg::Mode::kGlove;
  if (!msg::from_string(header.mode, parsed_mode)) {
    fail_header(path, line_number, "mode is not glove, ai or simple");
  }
  header.start_time_s = expect_header_number(path, line_number, json, kStartTimeField);
  if (!std::isfinite(header.start_time_s)) {
    fail_header(path, line_number, "start_time_s is not finite");
  }

  const Json& git_commit = expect_header_field(path, line_number, json, kGitCommitField);
  if (git_commit.is_string()) {
    header.git_commit = git_commit.get<std::string>();
  } else if (!git_commit.is_null()) {
    fail_header(path, line_number, "field \"git_commit\" is not a string or null");
  }
  return header;
}

bool try_parse_body_line(const std::string& text, RecordingLine& out) {
  const Json entry = Json::parse(text, nullptr, /*allow_exceptions=*/false);
  if (entry.is_discarded() || !entry.is_object() || entry.size() != kRecordingLineFieldCount) {
    return false;
  }
  const auto t_recv_it = entry.find(kReceivedTimeField);
  const auto topic_it = entry.find(kTopicField);
  const auto msg_it = entry.find(kMsgField);
  if (t_recv_it == entry.end() || topic_it == entry.end() || msg_it == entry.end()) {
    return false;
  }
  if (!t_recv_it->is_number() || !topic_it->is_string()) {
    return false;
  }
  const double t_recv_s = t_recv_it->get<double>();
  if (!std::isfinite(t_recv_s)) {
    return false;
  }
  out.t_recv_s = t_recv_s;
  out.topic = topic_it->get<std::string>();
  out.message = *msg_it;
  return true;
}

Recording read_recording_lines(const std::filesystem::path& path, RecordingStats& stats) {
  std::ifstream input(path, std::ios::binary);
  if (!input) {
    throw std::runtime_error("cannot open " + path.u8string());
  }

  Recording recording;
  bool has_header = false;
  std::string text;
  std::size_t line_number = 0;
  while (std::getline(input, text)) {
    ++line_number;
    if (is_blank_line(text)) {
      continue;
    }
    if (!has_header) {
      recording.header = parse_header_line(path, line_number, text);
      has_header = true;
      continue;
    }
    stats.total_lines += 1;
    RecordingLine line;
    if (!try_parse_body_line(text, line)) {
      stats.excluded[std::string(kReasonInvalidMessage)] += 1;
      continue;
    }
    recording.lines.push_back(std::move(line));
  }
  if (!has_header) {
    throw std::runtime_error(path.u8string() + ": empty recording file");
  }
  return recording;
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

std::vector<CleanLine> filter_and_sort_lines(const std::vector<RecordingLine>& parsed_lines, bool validate_messages,
                                             RecordingStats& stats) {
  std::vector<CleanLine> clean_lines;
  clean_lines.reserve(parsed_lines.size());

  for (std::size_t i = 0; i < parsed_lines.size(); ++i) {
    const RecordingLine& line = parsed_lines[i];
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

RouteIndex index_routes(const std::vector<CleanLine>& clean_lines) {
  RouteIndex by_ball_seq;
  for (const CleanLine& line : clean_lines) {
    if (line.topic != topics::kPlanRoute || !line.message.is_object()) {
      continue;
    }
    CheckLog log;
    const auto route = parse_message<msg::PlanRoute>(line.message, log);
    if (!route.has_value()) {
      continue;
    }
    by_ball_seq[route->ball_seq].push_back(RouteCandidate{line.t_recv_s, *route});
  }
  return by_ball_seq;
}

void update_snapshots(double t_now, const CleanLine* group_begin, const CleanLine* group_end, Snapshots& snapshots,
                      EpisodeTracker& tracker) {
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
        snapshots.game_state = GameSnapshot{t_now, *parsed};
      }
    } else if (line.topic == topics::kPlatformState) {
      if (const auto parsed = parse_message<msg::PlatformState>(line.message, log)) {
        if (parsed->is_e_stop || parsed->fault != msg::Fault::kNone) {
          tracker.reset_episode();
        }
        snapshots.platform_state = PlatformSnapshot{t_now, *parsed};
      }
    } else if (line.topic == topics::kVisionMaze) {
      if (const auto parsed = parse_message<msg::VisionMaze>(line.message, log)) {
        if (snapshots.maze.has_value() &&
            (snapshots.maze->msg.maze_id != parsed->maze_id ||
             snapshots.maze->msg.target_cell != parsed->target_cell)) {
          tracker.reset_episode();
        }
        snapshots.maze = MazeSnapshot{t_now, *parsed};
      }
    } else if (line.topic == topics::kPlanDistanceMap) {
      if (const auto parsed = parse_message<msg::PlanDistanceMap>(line.message, log)) {
        snapshots.distance_map = DistanceMapSnapshot{t_now, *parsed};
      }
    } else if (line.topic == topics::kPlanRoute) {
      if (const auto parsed = parse_message<msg::PlanRoute>(line.message, log)) {
        snapshots.latest_route = RouteCandidate{t_now, *parsed};
      }
    }
  }
}

void update_command_history(const CleanLine* group_begin, const CleanLine* group_end, const Snapshots& snapshots,
                            EpisodeTracker& tracker) {
  const std::optional<Cell> active_target =
      snapshots.maze.has_value() ? snapshots.maze->msg.target_cell : std::nullopt;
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
    if (snapshots.latest_route->msg.target_cell != active_target_cell) {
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
  if (best->msg.target_cell != active_target_cell) {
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
  if (maze.msg.target_cell != dmap.msg.target_cell) {
    reason = kReasonTargetMismatch;
    return false;
  }
  double route_age_ms = 0.0;
  const RouteCandidate* route =
      select_route(t_now, ball_seq, active_maze_id, maze.msg.target_cell, snapshots, routes_by_ball_seq, route_age_ms,
                   reason);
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
  const EpisodeKey key{game_id, maze_id, plan.maze->msg.target_cell, game.msg.mode};
  const bool episode_start = tracker.is_episode_start(key);
  const auto [prev_x, prev_y] =
      episode_start ? std::pair<std::optional<double>, std::optional<double>>{std::nullopt, std::nullopt}
                    : tracker.previous_command(maze_id, plan.maze->msg.target_cell, ball_seq);
  const bool is_platform_stale = platform_age_ms > static_cast<double>(constants::kControllerInputMaxAgeMs);
  const bool is_imitation = !is_platform_stale && plat.msg.source != msg::PlatformSource::kNone;

  TrainingRow row;
  row.game_id = game_id;
  row.maze_id = maze_id;
  row.target_cell = plan.maze->msg.target_cell;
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
  RecordingStats stats;
  stats.excluded = initial_excluded_counts();
  const Recording rec = read_recording_lines(path, stats);

  LoadedRecording loaded;
  loaded.path = path;
  loaded.header = rec.header;
  loaded.stats = std::move(stats);

  const std::vector<CleanLine> clean_lines = filter_and_sort_lines(rec.lines, validate_messages_, loaded.stats);
  const RouteIndex routes_by_ball_seq = index_routes(clean_lines);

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
    update_snapshots(t_now, group_begin, group_end, snapshots, tracker);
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
