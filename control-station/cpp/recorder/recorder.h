// Recorder (E.5, IF-09): writes one file per game. The TypeScript Recorder (control-station/recorder.ts) is the
// specification of this port.
//
// A game file opens when game/state shows state ready with a new game_id: the header, the retained messages
// (maze first), then every live message. It closes recording_tail_s after finished or e_stop, when the state goes
// back to setup, or when the next game becomes ready. Nothing is written between files.
//
// The Bus (main.cpp) has already dropped replayed messages (writer = replay), repeated deliveries and retained
// cs/variables, and has checked every message (IF-07). vision/image is not subscribed. Everything runs in the loop
// thread: the caller calls on_message() for each message and tick() every few milliseconds.
//
// A file that cannot be written throws std::runtime_error out of on_message(); main.cpp then closes the file and
// ends the program (design document, "Recorder stops or the disk is full").
#pragma once

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/json.h"
#include "ondos/recording_writer.h"
#include "recorder/retained_cache.h"

namespace ondos::control_station {

// The program id of IF-03; it is the writer of sys/online/recorder.
inline constexpr std::string_view kRecorderProgram = "recorder";

inline constexpr char kDefaultRecordingFolder[] = "recordings";  // IF-09; listed in .gitignore
inline constexpr double kDefaultRecordingTailS = 2.0;            // IF-09 recording_tail_s

struct RecorderSettings {
  std::filesystem::path recording_folder = kDefaultRecordingFolder;
  double recording_tail_s = kDefaultRecordingTailS;
  std::optional<std::string> git_commit;  // for the header
};

// IF-09: every topic except vision/image, as the patterns to subscribe to. The list is written out here, next to the
// Recorder; the test recorded_patterns_test.cpp checks it against shared/interfaces/topics.json, so a topic that is
// added there and not here fails the build instead of missing from every recording.
std::vector<std::string_view> recorded_patterns();

class Recorder {
 public:
  // The laptop clock of IF-03 (now_s in main.cpp).
  using Clock = std::function<double()>;
  // Subscribes again, so that the broker sends the retained messages again (Bus::resubscribe in main.cpp).
  using Resubscribe = std::function<void()>;

  Recorder(RecorderSettings settings, Clock clock, Resubscribe resubscribe);

  // ---- E.5 methods
  void on_message(std::string_view topic, const Json& msg, double t_recv_s);
  // Opens the file of a game. Needs the game/state of state ready with this game_id; does nothing without it.
  void open_file(const std::string& game_id);
  void close_file();

  // Closes the file when the tail after finished or e_stop is over. Called by a timer of the loop.
  void tick();

  [[nodiscard]] bool is_recording() const;

 private:
  // The fields of game/state the Recorder reads.
  struct GameState {
    std::string state;
    std::optional<std::string> game_id;
    std::optional<std::string> maze_id;
    std::string mode;
  };

  // Nothing when the message is not an object with a text state.
  static std::optional<GameState> read_game_state(const Json& msg);
  void apply_recording_settings(std::string_view topic, const Json& msg);
  void apply_recording_setting(std::string_view name, const Json& value);
  void on_game_state(const GameState& game_state, double t_recv_s);
  void start_tail(double t_recv_s);
  void cancel_tail();
  void write_snapshot(double received_at_s);
  void write_line(const RecordingLine& line);

  RecorderSettings settings_;
  Clock clock_;
  Resubscribe resubscribe_;
  RetainedCache retained_;
  // Per retained topic, the text of the message written last: the same retained message delivered again is not
  // written twice.
  std::map<std::string, std::string> written_retained_;
  std::unique_ptr<RecordingWriter> file_;
  std::optional<std::string> active_game_id_;
  std::optional<GameState> game_state_;  // the one that opened the file
  bool is_setup_during_tail_ = false;
  double active_tail_s_ = kDefaultRecordingTailS;  // recording_tail_s as it was when the file opened
  std::optional<double> tail_started_at_s_;
};

}  // namespace ondos::control_station
