// ReplayController (E.5, #331): the app's replay controls. The replay tool plays the file; this class sends it the
// commands through GamePanel and shows the replay position and the recorded state, time, progress and result in step
// with it, read from the file. The TypeScript replayController.ts (control-station/src/renderer) is the specification.
#pragma once

#include <chrono>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "app/game_panel.h"
#include "app/recording_states.h"
#include "app/top_bar.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"

namespace ondos::control_station {

class ReplayController {
 public:
  // recordings: the folder the replay tool plays from. on_seek is called when the tool goes to another position, before
  // it sends the messages of that position.
  ReplayController(EventLoop& loop, Bus& bus, GamePanel& game_panel, TopBar& top_bar,
                   std::filesystem::path recordings, std::function<void()> on_seek = {});
  ~ReplayController();
  ReplayController(const ReplayController&) = delete;
  ReplayController& operator=(const ReplayController&) = delete;
  ReplayController(ReplayController&&) = delete;
  ReplayController& operator=(ReplayController&&) = delete;

  // ---- E.5 methods
  // file is a name of files(). It is read in the background of the loop; Play works once it is read. Ignored while a
  // replay plays.
  void open(const std::string& file);
  // Starts the replay, or continues it after pause(); speed is used only when it starts.
  void play(double speed);
  void pause();
  // Also stops a replay that came online after the panel gave up on it (start timeout).
  void stop();
  // Goes to a position of the recording, in seconds since its start. Without a replay, Play starts there.
  void seek(double position_s);

  // The app calls it while the bus is not connected. As when the tool goes offline: the replay ends here, because the
  // panel no longer hears of it. If the tool still plays after the reconnect, Stop ends it.
  void on_bus_lost();

  // Not in the E.5 table (rule 9): every panel of the ImGui app draws itself once per frame.
  void draw();
  // The controls in the order they appear, for the UI log's layout line (E-T16).
  [[nodiscard]] std::vector<std::string> controls() const;

  // Reads the folder again. draw() does it whenever the list of files is opened.
  void refresh_files();
  // Newest first.
  [[nodiscard]] const std::vector<std::string>& files() const;

  [[nodiscard]] bool can_play() const;
  [[nodiscard]] bool can_pause() const;
  [[nodiscard]] bool can_stop() const;
  [[nodiscard]] bool can_seek() const;
  // The file, or what the panel waits for, or why something did not work.
  [[nodiscard]] const std::string& message() const;
  // "00:12 / 01:30" and the recorded game state there; empty while no recording is open.
  [[nodiscard]] std::string position_text() const;
  [[nodiscard]] std::string recorded_state_text() const;

 private:
  // kStarting: the replay command is sent, sys/online/replay is not true yet.
  enum class Phase { kIdle, kStarting, kPlaying, kPaused };

  void on_replay_online(bool is_online);
  void on_start_timeout();
  void on_reply(const msg::SysReply& reply);
  void send_seek(double position_s);
  void wait_for_seek_reply(std::chrono::milliseconds timeout, const char* timeout_text);
  void end_seek();
  void start_clock();
  void finish();
  void cancel_start_timer();
  void send_command(msg::Command cmd);
  void load_next_part(const std::shared_ptr<RecordingStatesReader>& reader);
  void show_file_info();
  [[nodiscard]] double duration_s() const;
  // The position the panel shows: under the mouse, on the way to, or played.
  [[nodiscard]] double shown_s() const;
  // Seconds since the start of the recording that the replay tool has played.
  [[nodiscard]] double played_s() const;
  void draw_choices();
  void draw_buttons();
  void draw_position();
  void draw_timeline();

  EventLoop& loop_;
  Bus& bus_;
  GamePanel& game_panel_;
  TopBar& top_bar_;
  std::filesystem::path recordings_;
  std::function<void()> on_seek_;
  SubscriptionId subscription_;
  SubscriptionId reply_subscription_;
  std::vector<std::string> files_;
  std::string file_;  // empty: none chosen
  std::shared_ptr<RecordingStatesReader> loading_;  // the file that is being read; a newer open() replaces it
  std::optional<RecordingStates> recording_;
  std::string message_;

  Phase phase_ = Phase::kIdle;
  double selected_speed_ = 1.0;
  double speed_ = 1.0;  // of the replay that plays
  std::optional<EventLoop::TimerId> start_timer_;
  // sys/online/replay: the tool is online only while it plays a file. A new replay waits until the last one has gone
  // offline, because the tool refuses a replay command while it still plays.
  bool is_tool_online_ = false;
  // Stop pressed while starting: the tool may have refused it (nothing was playing yet), so it is sent again when the
  // tool comes online, but only until then: a replay started later is another one.
  std::optional<double> stop_pending_until_s_;
  double started_s_ = 0.0;     // when the tool plays the first line
  double stopped_at_s_ = 0.0;  // played_s() when the last replay ended
  std::optional<double> paused_at_s_;
  double paused_total_s_ = 0.0;
  double start_at_s_ = 0.0;           // chosen before Play; back to 0 after a replay
  std::optional<double> seek_to_s_;   // sent to the tool, not reached yet
  std::string seek_request_id_;       // of seek_to_s_: a late reply may belong to an older seek
  std::optional<EventLoop::TimerId> seek_timer_;  // until the next reply
  std::optional<double> dragged_to_s_;            // the mouse holds the timeline here
};

}  // namespace ondos::control_station
