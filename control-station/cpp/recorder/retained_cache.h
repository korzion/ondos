// The newest retained message of every topic the Recorder has seen. At the start of a game they are written right
// after the header, so a replay has the maze, the distance map and the variable specs from the first line (IF-09).
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/recording.h"

namespace ondos::control_station {

class RetainedCache {
 public:
  // Replaces the older message of the topic.
  void keep(const std::string& topic, const Json& message, double t_recv_s);

  // What to write at the start of a game: the maze, then its distance map, then the rest by the time they arrived.
  // vision/maze and plan/distance_map count only when they belong to maze_id (an older maze must not reach the
  // replay). game/state is left out: the Recorder writes the message that opened the file itself.
  [[nodiscard]] std::vector<RecordingLine> snapshot(const std::optional<std::string>& maze_id) const;

 private:
  std::vector<RecordingLine> lines_;  // in the order the topics were first seen
};

}  // namespace ondos::control_station
