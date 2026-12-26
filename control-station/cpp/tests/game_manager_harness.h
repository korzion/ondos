// A GameManager with a test clock, a record of what it publishes and short ways to send it each input.
// The messages are valid examples of their topics; each test changes only the fields it is about.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "game_manager/game_manager.h"
#include "ondos/cell.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::control_station::test_support {

inline constexpr double kStartTimeS = 1797256800.0;  // 2026-12-14 14:00 UTC; any fixed Unix time would do
inline constexpr char kMazeId[] = "maze-a";
inline constexpr Cell kStartCell{0, 0};
inline constexpr int kStartDistanceCells = 10;

struct PublishedMessage {
  std::string topic;
  Json fields;
};

class GameManagerHarness {
 public:
  explicit GameManagerHarness(std::optional<msg::GameState> previous_state = std::nullopt,
                              GameVariables variables = default_game_variables())
      : game_manager_([this](std::string_view topic, Json fields) { record(topic, std::move(fields)); },
                      [this] { return now_s; }, std::move(previous_state), std::move(variables)) {}
  GameManagerHarness(const GameManagerHarness&) = delete;
  GameManagerHarness& operator=(const GameManagerHarness&) = delete;
  GameManagerHarness(GameManagerHarness&&) = delete;
  GameManagerHarness& operator=(GameManagerHarness&&) = delete;

  double now_s = kStartTimeS;
  std::vector<PublishedMessage> published;
  // target_cell of the next vision/maze and of the next plan/distance_map and plan/route; null = the exit marker.
  std::optional<Cell> maze_target_cell;
  std::optional<Cell> plan_target_cell;

  GameManager& game_manager() { return game_manager_; }
  void advance_s(double seconds) { now_s += seconds; }
  void tick() { game_manager_.tick(now_s); }

  // ---- inputs, stamped with the current time
  void command(msg::Command cmd, std::optional<std::string> request_id = std::nullopt,
               std::optional<msg::Mode> mode = std::nullopt) {
    msg::CsCommand message;
    message.cmd = cmd;
    message.mode = mode;
    message.request_id = std::move(request_id);
    game_manager_.on_command(deliver(message, msg::Writer::kCsApp));
  }

  void maze(const std::string& maze_id = kMazeId, std::optional<Cell> start_cell = kStartCell) {
    msg::VisionMaze message;
    message.maze_id = maze_id;
    message.rows = 2;
    message.cols = 2;
    message.walls = {{0, 0}, {0, 0}};
    message.start_cell = start_cell;
    message.exit_cell = Cell{1, 1};
    message.target_cell = maze_target_cell;
    game_manager_.on_maze(deliver(message, msg::Writer::kVision));
  }

  void distance_map(const std::string& maze_id = kMazeId, std::vector<std::vector<int>> steps = {{2, 1}, {1, 0}}) {
    msg::PlanDistanceMap message;
    message.maze_id = maze_id;
    message.rows = static_cast<int>(steps.size());
    message.cols = static_cast<int>(steps.front().size());
    message.steps = std::move(steps);
    message.target_cell = plan_target_cell;
    game_manager_.on_distance_map(deliver(message, msg::Writer::kVision));
  }

  void route(std::optional<int> distance_cells = kStartDistanceCells, std::optional<Cell> ball_cell = kStartCell,
             msg::RouteStatus status = msg::RouteStatus::kValid, const std::string& maze_id = kMazeId) {
    msg::PlanRoute message;
    message.maze_id = maze_id;
    message.status = status;
    message.ball_cell = ball_cell;
    message.distance_to_exit_cells = distance_cells;
    message.target_cell = plan_target_cell;
    game_manager_.on_route(deliver(message, msg::Writer::kVision));
  }

  void ball(double x_mm = 0.0, double y_mm = 0.0, bool is_visible = true, bool is_on_exit = false) {
    msg::VisionBall message;
    message.x_mm = x_mm;
    message.y_mm = y_mm;
    message.is_visible = is_visible;
    message.is_on_exit = is_on_exit;
    game_manager_.on_ball(deliver(message, msg::Writer::kVision));
  }

  void edit_state(msg::EditState state = msg::EditState::kClear) {
    msg::VisionEditState message;
    message.state = state;
    message.maze_id = kMazeId;
    game_manager_.on_edit_state(deliver(message, msg::Writer::kVision));
  }

  void platform(bool is_e_stop = false, msg::Fault fault = msg::Fault::kNone, int mode_button_presses = 0) {
    msg::PlatformState message;
    message.is_e_stop = is_e_stop;
    message.fault = fault;
    message.mode_button_presses = mode_button_presses;
    message.is_laptop_connected = true;
    game_manager_.on_platform_state(deliver(message, msg::Writer::kBridge));
  }

  void glove(bool is_connected = true) {
    msg::GloveState message;
    message.is_connected = is_connected;
    game_manager_.on_glove_state(deliver(message, msg::Writer::kBridge));
  }

  bool variables(const Json& changes) {
    Json message = changes;
    message["timestamp_s"] = now_s;
    return game_manager_.on_variables(message);
  }

  // Every live input once, fresh, with the ball in the start cell and the playfield clear. Without the ball when the
  // test sends its own ball frame.
  void send_live_inputs(bool with_ball = true) {
    edit_state();
    platform();
    glove();
    if (with_ball) {
      ball();
    }
    route();
  }

  // A known maze with a path, Vision online and fresh live inputs: setup -> ready.
  void make_ready() {
    game_manager_.on_online("vision", true);
    maze();
    distance_map();
    send_live_inputs();
  }

  void start_playing() {
    make_ready();
    command(msg::Command::kStart);
  }

  // ---- what GameManager published
  [[nodiscard]] std::vector<Json> messages_on(std::string_view topic) const {
    std::vector<Json> messages;
    for (const PublishedMessage& message : published) {
      if (message.topic == topic) {
        messages.push_back(message.fields);
      }
    }
    return messages;
  }

  [[nodiscard]] Json last_state() const { return last_on(topics::kGameState); }
  [[nodiscard]] std::string state() const { return last_state().at("state").get<std::string>(); }
  [[nodiscard]] Json last_reply() const { return last_on(topics::sys_reply(kGameManagerProgram)); }

  [[nodiscard]] Json last_on(std::string_view topic) const {
    const std::vector<Json> messages = messages_on(topic);
    return messages.empty() ? Json() : messages.back();
  }

 private:
  template <typename Message>
  Delivered<Message> deliver(Message message, msg::Writer writer) {
    Delivered<Message> delivered;
    delivered.envelope.timestamp_s = now_s;
    delivered.envelope.seq = seq_++;
    delivered.envelope.writer = std::string(msg::to_string(writer));
    delivered.message = std::move(message);
    delivered.t_recv_s = now_s;
    return delivered;
  }

  void record(std::string_view topic, Json fields) { published.push_back({std::string(topic), std::move(fields)}); }

  std::uint64_t seq_ = 0;
  GameManager game_manager_;
};

}  // namespace ondos::control_station::test_support
