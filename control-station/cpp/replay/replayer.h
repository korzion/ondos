// Replay mode of the playback tool (IF-09): plays one recording on the live broker. The Python Replayer
// (shared/tools/replay/replay.py) is the specification of this port.
//
// - Every line goes out on its own topic with the recorded gaps divided by the speed; timestamp_s moves to the replay
//   clock, seq and the other fields stay.
// - Safe replay (E-R11): writer = replay and retain = false in every message, and a topic whose real writer is online
//   is skipped. The bridge, GameManager, the controllers and the Recorder ignore writer = replay.
// - A line that no longer passes the interface check is not repaired: it is left out, counted, and logged once per
//   topic.
// - The file is read while it plays, one line ahead, so a long recording starts at once. A damaged line (not JSON, or
//   the end of a file whose Recorder was killed) counts as invalid too.
// - A seek goes to another position of the recording (cs/command replay_seek). It reads the lines up to there without
//   playing them, a part at a time, then sends the last messages (retained, or at most 1 s old) again, so that the
//   views show the maze, the route and the ball of that position, also while the replay is paused.
// - The Bus of a replay lives as long as the replay, so sys/online/replay is true only while a file plays.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/recording.h"

namespace ondos::control_station {

inline constexpr std::string_view kReplayProgram = "replay";  // program id of IF-03 and envelope writer

// The first line of a topic that does not pass the interface check, or the first damaged line.
struct InvalidLine {
  std::string topic;  // empty for a damaged line
  std::size_t line_number = 0;
  std::string reason;
};

class Replayer {
 public:
  using Finished = std::function<void()>;
  // is_done is false when the replay ended before it reached the position.
  using Sought = std::function<void(bool is_done)>;

  // Opens the file and reads up to the first line that may be played. Throws std::runtime_error if it is not a
  // recording, std::invalid_argument for a speed that is not in IF-07.
  Replayer(EventLoop& loop, const BusOptions& options, const std::filesystem::path& file, double speed);
  ~Replayer();
  Replayer(const Replayer&) = delete;
  Replayer& operator=(const Replayer&) = delete;
  Replayer(Replayer&&) = delete;
  Replayer& operator=(Replayer&&) = delete;

  // False when the recording holds nothing that may be played.
  [[nodiscard]] bool has_lines() const;

  // Goes online and plays. on_finished is called once: when the last line is played, when stop() is called, or when no
  // broker answers in 5 s (then failure() says so). This object must outlive the call.
  void start(Finished on_finished);

  // While paused nothing is published, and the paused time is added to the timestamp_s shift.
  void pause();
  void resume();
  void stop();

  // Goes to a position, in seconds of the recording since its first replayed line, forward or back; a paused replay
  // stays paused and shows the messages of that position. Nothing is published until on_sought is called, once and
  // never from inside this call. Not while is_seeking() or is_finished(). Throws std::runtime_error if the file cannot
  // be read again; the replay then goes on as before.
  void seek(double position_s, Sought on_sought);
  [[nodiscard]] bool is_seeking() const;

  [[nodiscard]] bool is_finished() const;
  [[nodiscard]] const std::optional<std::string>& failure() const;  // why nothing was played; no value otherwise
  [[nodiscard]] std::size_t sent_count() const;
  [[nodiscard]] std::size_t skipped_count() const;  // the real writer was online
  [[nodiscard]] std::size_t invalid_count() const;
  [[nodiscard]] const std::vector<InvalidLine>& first_invalid_lines() const;  // one per topic

  // "replayed 812 messages, skipped 3 (real writer online), 1 invalid (line 8: ...)"
  [[nodiscard]] std::string summary() const;

 private:
  struct Seek {
    double position_s = 0.0;
    Sought on_sought;
    std::map<std::string, RecordingLine> last_lines;  // the last line of each topic that was read past
  };

  void wait_for_connection();
  void begin();
  void play_due_lines();
  void read_past_lines();
  void finish_seek();
  void play(const RecordingLine& line);
  void read_next_line();
  void keep_first_timestamp(const RecordingLine& line);
  void count_invalid(const std::string& topic, std::size_t line_number, const std::string& reason);
  void finish();
  void cancel_timer();
  [[nodiscard]] bool is_writer_online(std::string_view topic) const;
  [[nodiscard]] double played_s() const;  // since begin(), without the paused time

  EventLoop& loop_;
  std::filesystem::path file_;
  Bus bus_;
  double speed_;
  std::optional<RecordingReader> reader_;  // no value when the file is finished, so that it is closed
  std::optional<RecordingLine> next_line_;  // the next line that may be played
  double first_recv_s_ = 0.0;               // t_recv_s of the first one
  Finished on_finished_;
  std::map<std::string, bool> online_;  // sys/online/<program>, by topic
  std::optional<EventLoop::TimerId> timer_;
  std::string broker_address_;  // host:port, for failure()
  double connect_deadline_s_ = 0.0;
  std::optional<std::string> failure_;

  bool has_begun_ = false;
  bool is_finished_ = false;
  double start_s_ = 0.0;
  std::optional<double> paused_at_s_;
  double paused_total_s_ = 0.0;
  std::optional<Seek> seek_;
  std::optional<double> first_timestamp_s_;  // recorded timestamp_s that belongs to the start of the replay

  std::size_t sent_count_ = 0;
  std::size_t skipped_count_ = 0;
  std::set<std::size_t> invalid_line_numbers_;  // a line that is read again after a seek counts once
  std::vector<InvalidLine> first_invalid_lines_;
};

}  // namespace ondos::control_station
