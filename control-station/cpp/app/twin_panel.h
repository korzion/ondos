// TwinPanel (E.5, PORTING.md section 9; was TwinTab and ThreeTwinViewport, control-station/src/renderer/twinTab.ts and
// threeTwinViewport.ts): the 3D Twin of the maze, the ball and the plate tilt, from live or replayed messages, with
// the ball position (x, y in mm) and the plate tilt per axis (roll and pitch in degrees) as plain numbers.
//
// While the panel is open it receives the maze, the ball, the plate tilt and the AI's target points, checks how old
// they are and draws a frame whenever the panel is shown (E-R6: 60 FPS, at most 20 ms from message to screen). A
// hidden panel draws nothing (E.10).
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "app/test_log.h"
#include "app/twin_scene.h"
#include "ondos/bus.h"
#include "ondos/json.h"

namespace ondos::control_station {

// E-T14 frame log (control-station/src/common/twinLog.ts): on when ONDOS_TWIN_LOG names a file. One line per frame the
// Twin draws, {t_s, drawn_s, sent_s}, and a line {t_s, display_hz} with the refresh rate of the screen the window is
// on, written when the window is shown and when it moved to another screen.
inline constexpr char kTwinLogEnvironment[] = "ONDOS_TWIN_LOG";

// How long each message may be missing before the twin reacts (reader tables for the 3D Twin).
inline constexpr double kTwinBallMaxAgeMs = 200.0;      // IF-04 vision/ball: freeze the view
inline constexpr double kTwinPlatformMaxAgeMs = 200.0;  // IF-02 platform/state: freeze the view, show a stale warning
inline constexpr double kTwinAiStatusMaxAgeMs = 1000.0;  // IF-06 ai/status: hide the AI overlay

// The clocks TwinPanel reads; the tests give their own.
struct TwinClocks {
  std::function<double()> bus_now_s;   // the clock of the envelope timestamp_s and of t_recv_s (ondos::now_s)
  std::function<double()> wall_now_s;  // wall-clock time of a log line (t_s), as Date.now() was
};
TwinClocks system_twin_clocks();

class TwinPanel {
 public:
  TwinPanel(Bus& bus, TestLog twin_log, TwinClocks clocks = system_twin_clocks());
  ~TwinPanel();
  TwinPanel(const TwinPanel&) = delete;
  TwinPanel& operator=(const TwinPanel&) = delete;
  TwinPanel(TwinPanel&&) = delete;
  TwinPanel& operator=(TwinPanel&&) = delete;

  // ---- E.5 methods (of the view, which is part of the panel now)
  void set_maze(const Json& message);  // a vision/maze message
  void update(const TwinFrame& frame);
  void set_stale(bool is_stale);

  // E.5 and E.10: messages are received only while the panel is open. Not in the E.5 table (rule 9, as CameraPanel).
  void on_open();
  void on_close();
  // The panel is open but not shown in this frame (another panel's tab in its dock, or collapsed). The TypeScript tab
  // was closed then; here it stays subscribed, so the scene is up to date when it is shown again, but the messages that
  // came meanwhile were never drawn, so they leave the frame log and the delay in the corner.
  void on_hidden();
  // A message of vision/maze, vision/ball, platform/state or ai/status, as the subscriptions give it; other topics
  // are ignored.
  void on_message(const ReceivedMessage& received);
  // One frame, inside the panel's window.
  void draw();

  // The E-T14 screen line: the window was shown, or moved to a screen with this refresh rate (0 when unknown).
  void log_display(double display_hz);

  // ---- for the tests: one frame without ImGui, as draw() runs it, and what it showed. draw_view draws the frame;
  // the frame is logged as drawn after it (E-T14: the end of the frame).
  void run_frame(const std::function<void()>& draw_view = {});
  [[nodiscard]] bool is_subscribed() const;
  [[nodiscard]] const TwinScene& scene() const { return scene_; }
  // The frame the last run_frame() built and gave to update(), before the stale view kept its old values.
  [[nodiscard]] const TwinFrame& built_frame() const { return built_frame_; }
  [[nodiscard]] const std::string& status_text() const { return status_text_; }
  [[nodiscard]] const std::string& stats_text() const { return stats_text_; }
  [[nodiscard]] std::string numbers_text() const;
  void toggle_stats();

 private:
  struct LatestMessage {
    Json msg;
    double t_recv_s = 0.0;
  };

  static std::optional<double> t_recv_of(const std::optional<LatestMessage>& latest);
  std::optional<LatestMessage> receive(const ReceivedMessage& received);
  [[nodiscard]] std::vector<std::string_view> stale_topics(double now_s) const;
  [[nodiscard]] TwinFrame build_frame(double now_s, const std::vector<std::string_view>& stale) const;
  [[nodiscard]] BallLook ball_look(bool is_ball_stale) const;
  void show_status(const std::vector<std::string_view>& stale, BallLook look);
  void end_frame(double drawn_s);
  void count_frame(double now_s);
  void start_stats_period(double now_s);
  void draw_overlays(ImVec2 view_min, ImVec2 view_size);
  void handle_mouse(ImVec2 view_size);

  Bus& bus_;
  TestLog twin_log_;
  TwinClocks clocks_;
  TwinScene scene_;
  bool has_maze_ = false;
  std::optional<LatestMessage> ball_;
  std::optional<LatestMessage> platform_;
  std::optional<LatestMessage> ai_status_;
  std::vector<SubscriptionId> subscriptions_;
  // For the FPS and delay shown in the corner and in the E-T14 log (E-R6): the send times (timestamp_s) of the
  // messages that came since the last frame.
  std::vector<double> undrawn_sent_s_;
  int frames_in_period_ = 0;
  double largest_delay_ms_ = 0.0;
  double period_start_s_ = 0.0;
  bool is_stats_shown_ = true;
  std::string status_text_;
  std::string stats_text_;
  TwinFrame built_frame_;
};

}  // namespace ondos::control_station
