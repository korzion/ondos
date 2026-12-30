#include "app/recording_states.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>
#include <string>

#include "ondos/generated/topics.h"
#include "replay/replay_rules.h"

namespace ondos::control_station {
namespace {

template <typename Value>
bool read_name(const Json& message, const char* field, Value& out) {
  const auto found = message.find(field);
  return found != message.end() && found->is_string() && msg::from_string(found->get<std::string>(), out);
}

bool read_number(const Json& message, const char* field, double& out) {
  const auto found = message.find(field);
  if (found == message.end() || !found->is_number()) {
    return false;
  }
  out = found->get<double>();
  return true;
}

// Only the fields that are shown, not the whole message check: a recording made before a field was added to game/state
// still shows its states.
std::optional<RecordedGameState> read_game_state(const RecordingLine& line) {
  RecordedGameState state;
  state.t_recv_s = line.t_recv_s;
  const bool is_complete = line.message.is_object() && read_name(line.message, "state", state.state) &&
                           read_name(line.message, "mode", state.mode) &&
                           read_name(line.message, "result", state.result) &&
                           read_number(line.message, "elapsed_s", state.elapsed_s) &&
                           read_number(line.message, "progress_pct", state.progress_pct);
  return is_complete ? std::optional(state) : std::nullopt;
}

}  // namespace

RecordingStatesReader::RecordingStatesReader(const std::filesystem::path& path) : reader_(path) {}

bool RecordingStatesReader::read_some(std::size_t max_lines) {
  for (std::size_t count = 0; count < max_lines; ++count) {
    std::optional<RecordingLine> line;
    try {
      line = reader_.next();
    } catch (const std::runtime_error&) {
      continue;  // a damaged line: the replay tool leaves it out and reports it
    }
    if (!line) {
      if (!has_playable_line_) {
        throw std::runtime_error("the recording has no line that can be played");
      }
      return true;
    }
    take(*line);
  }
  return false;
}

const RecordingStates& RecordingStatesReader::states() const { return states_; }

void RecordingStatesReader::take(const RecordingLine& line) {
  if (line.topic == topics::kGameState) {
    if (const auto state = read_game_state(line)) {
      states_.game_states.push_back(*state);
    }
    return;
  }
  if (!is_replayable(line.topic) || !line.message.is_object()) {
    return;
  }
  if (!has_playable_line_) {
    states_.start_t_recv_s = line.t_recv_s;
    has_playable_line_ = true;
  }
  states_.end_t_recv_s = line.t_recv_s;
}

std::optional<RecordedGameState> game_state_at(const std::vector<RecordedGameState>& game_states, double t_recv_s) {
  // Binary search: game/state comes at 10 Hz, so a long game has thousands of them.
  const auto after = std::upper_bound(game_states.begin(), game_states.end(), t_recv_s,
                                      [](double t_s, const RecordedGameState& state) { return t_s < state.t_recv_s; });
  return after == game_states.begin() ? std::nullopt : std::optional(*std::prev(after));
}

}  // namespace ondos::control_station
