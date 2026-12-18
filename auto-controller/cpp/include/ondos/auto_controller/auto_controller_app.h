// Runtime coordinator of D · Auto Controller (design document D.5, D.7, D.8, IF-06).
// Validates bus inputs, enforces freshness and mode gating, runs AI or PID, and publishes
// target tilts, ai/status, variables_spec, and sys/reply/auto_controller.
#pragma once

#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/output_shaper.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/target_tilt.h"
#include "ondos/cell.h"
#include "ondos/freshness.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::auto_controller {

struct AutoControllerAppOptions {
  std::filesystem::path models_dir;
  std::optional<std::filesystem::path> config_path;
  bool load_default_model = true;
  std::optional<AIController> initial_ai_controller;
};

class AutoControllerApp {
 public:
  static constexpr double kStatusRateHz = 10.0;
  static constexpr double kStatusPeriodS = 1.0 / kStatusRateHz;
  static constexpr std::size_t kMaxCachedSamples = 64;
  static constexpr double kInitialMaxTiltFallbackDeg = 10.0;

  using PublishFn = std::function<void(std::string_view topic, const Json& fields)>;
  using ClockFn = std::function<double()>;
  using Options = AutoControllerAppOptions;

  explicit AutoControllerApp(PublishFn publish = {}, ClockFn clock = {}, Options options = {});

  // Publishes initial ai/variables_spec and pid/variables_spec.
  void start();

  // Generic dispatcher for subscribed bus topics (vision/*, plan/*, platform/*, game/state, cs/variables/*).
  void on_message(std::string_view topic, const Json& msg);

  void on_game_state(const Json& msg);
  void on_maze(const Json& msg);
  void on_distance_map(const Json& msg);
  void on_platform_state(const Json& msg);
  void on_platform_variables_spec(const Json& msg);
  void on_vision_online(const Json& msg);
  void on_ball(const Json& msg);
  void on_route(const Json& msg);
  void on_ai_variables(const Json& msg);
  void on_pid_variables(const Json& msg);

  // Evaluates current controller health/status and publishes ai/status.
  msg::AiStatusMessage tick(std::optional<double> at_s = std::nullopt);

  [[nodiscard]] const Json& ai_settings() const { return ai_values_; }
  [[nodiscard]] const Json& pid_settings() const { return pid_values_; }
  [[nodiscard]] std::optional<double> max_tilt_deg() const { return max_tilt_deg_; }
  [[nodiscard]] std::optional<std::string> model_version() const;

 private:
  struct CachedBall {
    std::int64_t seq = 0;
    double timestamp_s = 0.0;
    msg::VisionBall msg;
  };

  struct CachedRoute {
    std::int64_t ball_seq = 0;
    double timestamp_s = 0.0;
    msg::PlanRoute msg;
  };

  struct CachedMaze {
    std::string maze_id;
    std::optional<Cell> target_cell;
  };

  struct CachedDistanceMap {
    std::string maze_id;
    std::optional<Cell> target_cell;
  };

  struct StatusDecision {
    msg::AiStatus status = msg::AiStatus::kIdle;
    msg::ActiveController active_controller = msg::ActiveController::kNone;
    std::vector<BoardPoint> route_points;
  };

  static void cache_ball(std::deque<CachedBall>& queue, const CachedBall& entry);
  static void cache_route(std::deque<CachedRoute>& queue, const CachedRoute& entry);
  static const CachedBall* find_ball(const std::deque<CachedBall>& queue, std::int64_t seq);
  static const CachedRoute* find_route(const std::deque<CachedRoute>& queue, std::int64_t ball_seq);

  [[nodiscard]] bool is_between_games() const;
  void reset_controllers();

  void load_persisted_config();
  void save_persisted_config() const;
  bool load_ai_model(const std::optional<std::string>& version, std::string* error_out = nullptr);
  bool apply_model_version(std::string_view version, std::string* error_out = nullptr);

  void publish_ai_variables_spec();
  void publish_pid_variables_spec();
  void publish_reply(std::optional<std::string_view> request_id, msg::ReplyResult result,
                     std::optional<std::string_view> reason = std::nullopt);
  msg::AiStatusMessage publish_status(msg::AiStatus status, msg::ActiveController active_controller,
                                      const std::vector<BoardPoint>& route_points);
  void publish_status_if_changed(msg::AiStatus status, msg::ActiveController active_controller,
                                 const std::vector<BoardPoint>& route_points);

  std::optional<msg::AiStatus> check_game_and_platform(double at_s, msg::ActiveController& active_ctrl) const;
  std::optional<msg::AiStatus> check_vision_and_maps(double at_s, const CachedBall* ball) const;
  std::optional<msg::AiStatus> check_route_and_model(double at_s, msg::ActiveController active_ctrl,
                                                     const CachedBall& ball,
                                                     const CachedRoute* route) const;
  void resolve_tick_route_pair(const CachedBall& latest_ball, CachedBall& out_ball,
                               std::optional<CachedRoute>& out_route) const;
  StatusDecision evaluate_pair_status(double at_s, const CachedBall& ball,
                                      const CachedRoute& route) const;
  StatusDecision evaluate_tick_status(double at_s) const;

  void try_publish_for_seq(std::int64_t ball_seq, double at_s);
  void run_and_publish_cycle(std::int64_t ball_seq, const CachedBall& ball, const CachedRoute& route,
                             msg::ActiveController active_controller,
                             const std::vector<BoardPoint>& route_points);
  void publish_ai_command(const CachedBall& ball, const CachedRoute& route,
                          const msg::PlatformState& platform, const std::string& maze_id,
                          double max_tilt_deg);
  void publish_pid_command(const CachedBall& ball, const CachedRoute& route,
                           const std::string& maze_id, double max_tilt_deg);

  PublishFn publish_;
  ClockFn clock_;
  Options options_;

  Json ai_values_;
  Json pid_values_;
  PIDController pid_;
  OutputShaper ai_shaper_;
  OutputShaper pid_shaper_;

  std::optional<AIController> ai_controller_;
  std::optional<std::string> pending_model_version_;

  std::optional<msg::GameState> game_state_;
  Freshness game_freshness_{static_cast<double>(constants::kGameStateMaxAgeMs)};
  std::optional<msg::PlatformState> platform_state_;
  Freshness platform_freshness_{static_cast<double>(constants::kControllerInputMaxAgeMs)};

  std::optional<CachedMaze> maze_;
  std::optional<CachedDistanceMap> distance_map_;
  std::optional<bool> vision_online_;
  std::optional<double> max_tilt_deg_;

  std::deque<CachedBall> balls_by_seq_;
  std::deque<CachedRoute> routes_by_ball_seq_;
  std::optional<CachedBall> latest_ball_;
  std::optional<CachedRoute> latest_route_;
  std::optional<CachedBall> last_matched_ball_;
  std::optional<CachedRoute> last_matched_route_;

  TargetTiltDeg previous_action_{};
  std::optional<double> previous_ball_ts_;
  std::optional<std::int64_t> last_answered_ball_seq_;
  bool controller_fault_ = false;
  std::optional<msg::AiStatus> last_published_status_;
};

}  // namespace ondos::auto_controller
