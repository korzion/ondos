// MazeView (E.5): the 2D maze with the path to the target, the target and the ball. In setup and ready a click on a
// cell selects it as the target (set_target, IF-07). The target shown is always the one Vision reports in
// vision/maze.target_cell, never the click itself (PORTING.md section 8). What is drawn is worked out in maze_scene.h.
#pragma once

#include <optional>
#include <string>
#include <vector>

#include "app/command_sender.h"
#include "app/maze_scene.h"
#include "app/redraw_timer.h"
#include "app/ui_log.h"
#include "ondos/bus.h"
#include "ondos/generated/messages.h"

namespace ondos::control_station {

class MazeView {
 public:
  // Subscribes for the whole life of the app, so the retained maze is there when the panel opens. Replayed messages
  // are drawn like live ones; only game/state is live only, because it decides whether a click sends a command.
  MazeView(Bus& bus, CommandSender& sender, UiLog& ui_log);
  ~MazeView();
  MazeView(const MazeView&) = delete;
  MazeView& operator=(const MazeView&) = delete;
  MazeView(MazeView&&) = delete;
  MazeView& operator=(MazeView&&) = delete;

  // ---- E.5 methods
  void on_maze(const Delivered<msg::VisionMaze>& maze);
  void on_distance_map(const Delivered<msg::PlanDistanceMap>& map);
  void on_ball(const Delivered<msg::VisionBall>& ball);
  // Sends set_target; does nothing while can_select_target() is false or for a cell outside the maze. Vision checks
  // the rest (the start cell), and its answer is shown under the maze.
  void select_target(int row, int col);
  void draw();

  // ---- Not in the E.5 table (rule 9, noted on #328)
  // True in setup and ready (IF-07) while a live maze is shown: a cell of a replayed maze means nothing to Vision.
  [[nodiscard]] bool can_select_target() const;
  // The line under the maze: the target, and the answer to the last click. Empty while there is no maze.
  [[nodiscard]] std::string status_line() const;
  // What draw() showed last; empty while there is no maze.
  [[nodiscard]] const std::optional<MazeScene>& scene() const;

 private:
  void on_event(const msg::VisionEvent& event);
  void renew_scene();

  Bus& bus_;
  CommandSender& sender_;
  UiLog& ui_log_;
  std::vector<SubscriptionId> subscriptions_;
  std::optional<msg::State> game_state_;
  MazeInputs inputs_;
  bool is_maze_replayed_ = false;
  RedrawTimer redraw_timer_;
  std::optional<MazeScene> scene_;
  bool has_sent_target_ = false;
  std::optional<std::string> last_request_id_;  // empty when the last set_target could not be sent
};

}  // namespace ondos::control_station
