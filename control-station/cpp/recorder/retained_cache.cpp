#include "recorder/retained_cache.h"

#include <algorithm>
#include <iterator>
#include <string_view>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr std::string_view kMazeIdField = "maze_id";

enum SnapshotRank { kMazeFirst, kDistanceMapSecond, kOthersLast };

SnapshotRank snapshot_rank(std::string_view topic) {
  if (topic == topics::kVisionMaze) {
    return kMazeFirst;
  }
  return topic == topics::kPlanDistanceMap ? kDistanceMapSecond : kOthersLast;
}

bool belongs_to_maze(const RecordingLine& line, const std::optional<std::string>& maze_id) {
  if (line.topic != topics::kVisionMaze && line.topic != topics::kPlanDistanceMap) {
    return true;
  }
  if (!maze_id || !line.message.is_object()) {
    return false;
  }
  const auto found = line.message.find(kMazeIdField);
  return found != line.message.end() && found->is_string() && found->get<std::string>() == *maze_id;
}

}  // namespace

void RetainedCache::keep(const std::string& topic, const Json& message, double t_recv_s) {
  const auto known = std::find_if(lines_.begin(), lines_.end(),
                                  [&topic](const RecordingLine& line) { return line.topic == topic; });
  if (known == lines_.end()) {
    lines_.push_back(RecordingLine{t_recv_s, topic, message});
    return;
  }
  known->t_recv_s = t_recv_s;
  known->message = message;
}

std::vector<RecordingLine> RetainedCache::snapshot(const std::optional<std::string>& maze_id) const {
  std::vector<RecordingLine> lines;
  std::copy_if(lines_.begin(), lines_.end(), std::back_inserter(lines), [&maze_id](const RecordingLine& line) {
    return line.topic != topics::kGameState && belongs_to_maze(line, maze_id);
  });
  std::stable_sort(lines.begin(), lines.end(), [](const RecordingLine& left, const RecordingLine& right) {
    const SnapshotRank left_rank = snapshot_rank(left.topic);
    const SnapshotRank right_rank = snapshot_rank(right.topic);
    return left_rank != right_rank ? left_rank < right_rank : left.t_recv_s < right.t_recv_s;
  });
  return lines;
}

}  // namespace ondos::control_station
