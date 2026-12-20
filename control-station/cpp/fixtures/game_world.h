// Stands in for Vision, the platform bridge and the glove in the GameManager tests (E-T10, E-T11, E-T12, E-T13,
// E-T15).
//
// GameWorld publishes what GameManager reads, at a fixed rate, from valid example messages: the maze and its distance
// map, ball and route, edit state, platform and glove state. A test changes one field at a time (a hand in the
// playfield, a new maze, an E-stop, a stream that stops) and watches what GameManager does.
#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/json.h"

namespace ondos::control_station {

// The world fields and their healthy values. change() takes a JSON object with some of these keys, as the E fixture
// files give them.
Json healthy_world();

// One camera frame sent by the test (E-T11, E-T13) while is_ball_publishing is off.
struct BallFrame {
  struct PositionMm {
    double x_mm = 0.0;
    double y_mm = 0.0;
  };

  bool is_on_exit = false;
  std::optional<PositionMm> position_mm;  // none: the example's position
  // false: the route keeps the example's distance_to_exit_cells. true: it sends distance_to_exit_cells, where none is
  // an unknown distance (null). A distance with false is refused.
  bool is_distance_given = false;
  std::optional<int> distance_to_exit_cells;
  std::optional<bool> is_visible;  // none: the world's is_ball_visible
};

// A healthy game world on the bus, changed field by field from a test. Everything runs in the loop thread: call it
// from there (or before run()).
class GameWorld {
 public:
  // examples holds the topic's own fields (no envelope) of vision/ball, vision/maze, plan/distance_map, plan/route,
  // vision/edit_state, platform/state and glove/state, keyed by topic. Throws std::invalid_argument when one is
  // missing, or when rate_hz does not give a period of at least 1 ms.
  GameWorld(EventLoop& loop, const BusOptions& options, Json examples, double rate_hz);
  ~GameWorld();
  // The timer holds a pointer to the object, so it must not move or be copied.
  GameWorld(const GameWorld&) = delete;
  GameWorld& operator=(const GameWorld&) = delete;
  GameWorld(GameWorld&&) = delete;
  GameWorld& operator=(GameWorld&&) = delete;

  // Connects as vision and bridge (sys/online = true), publishes the maze, then one frame per period.
  void start();

  // Stops every stream and takes both stand-ins offline (sys/online/vision and sys/online/bridge = false). A second
  // call does nothing, so a test may take the world offline mid-game (E-T15) and still close it at the end.
  void close();

  // Changes world fields (keys of healthy_world()). A new maze_id is published as a new scan; a change of edit_state or
  // is_edit_state_publishing publishes the edit state at once. Throws std::invalid_argument for an unknown key or a
  // value of another JSON type than its healthy value, and changes nothing then.
  void change(const Json& changes);

  // Back to the healthy world.
  void reset();

  // vision/maze and plan/distance_map of the current maze_id, as Vision sends after a validated scan.
  void publish_scan();

  // One camera frame from the test. Needs a connected world: vision/ball is a live topic and is dropped otherwise.
  // Throws std::invalid_argument for a distance_to_exit_cells without is_distance_given.
  void publish_ball_frame(const BallFrame& frame);

 private:
  void publish_frame();
  void publish_ball(const Json& ball_changes, const Json& route_changes);
  [[nodiscard]] Json route(const std::string& route_status, const Json& ball_seq) const;
  void publish_edit_state();
  [[nodiscard]] bool is_edit_state_due() const;
  [[nodiscard]] bool is_on(std::string_view field) const;
  [[nodiscard]] const Json& example(std::string_view topic) const;

  EventLoop& loop_;
  std::chrono::milliseconds period_ms_;
  Bus vision_;
  Bus bridge_;
  Json examples_;
  Json fields_;
  std::optional<double> last_edit_state_s_;  // none: no edit state sent yet, so the first frame sends one
  std::optional<EventLoop::TimerId> timer_;
};

}  // namespace ondos::control_station
