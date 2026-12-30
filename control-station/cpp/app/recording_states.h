// The game/state lines of a recording (IF-09), for ReplayController (#331). The replay tool never publishes game/state
// (GameManager keeps running), so the app reads the recorded states from the file and shows the one that matches the
// replay position. The TypeScript replayStates.ts (control-station/src/renderer) is the specification, except for a
// damaged line: the C++ replay tool leaves it out and plays on (replay/replayer.h), so it is left out here too.
#pragma once

#include <cstddef>
#include <filesystem>
#include <optional>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/recording.h"

namespace ondos::control_station {

struct RecordedGameState {
  double t_recv_s = 0.0;  // when the Recorder received it; the replay tool keeps these gaps
  msg::State state = msg::State::kSetup;
  msg::Mode mode = msg::Mode::kGlove;
  double elapsed_s = 0.0;
  double progress_pct = 0.0;
  msg::Result result = msg::Result::kNone;
};

struct RecordingStates {
  // t_recv_s of the first and the last line the replay tool plays: the ends of the replay position.
  double start_t_recv_s = 0.0;
  double end_t_recv_s = 0.0;
  std::vector<RecordedGameState> game_states;  // in file order, so t_recv_s only grows
};

// Reads a recording a part at a time: a long game has tens of megabytes, and the app's window has to go on meanwhile.
class RecordingStatesReader {
 public:
  // Opens the file. Throws std::runtime_error if it is not a recording.
  explicit RecordingStatesReader(const std::filesystem::path& path);

  // Reads up to max_lines lines; true when the end of the file is reached. Throws std::runtime_error at the end of a
  // recording without a line the replay tool can play.
  bool read_some(std::size_t max_lines);

  // Complete once read_some() returned true.
  [[nodiscard]] const RecordingStates& states() const;

 private:
  void take(const RecordingLine& line);

  RecordingReader reader_;
  RecordingStates states_;
  bool has_playable_line_ = false;
};

// The last recorded game state received at or before t_recv_s; no value before the first one.
std::optional<RecordedGameState> game_state_at(const std::vector<RecordedGameState>& game_states, double t_recv_s);

}  // namespace ondos::control_station
