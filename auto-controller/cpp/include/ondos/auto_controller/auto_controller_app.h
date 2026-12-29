// Runtime coordinator of D · Auto Controller (design document D.5, D.7, D.8, IF-06).
// Validates bus inputs, enforces freshness and mode gating, runs AI or PID, and publishes
// target tilts, ai/status, variables_spec, and sys/reply/auto_controller.
#pragma once

#include <chrono>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/auto_controller/ai_controller.h"
#include "ondos/auto_controller/output_shaper.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/auto_controller/resting_ball_push.h"
#include "ondos/auto_controller/stuck_ball_rescue.h"
#include "ondos/auto_controller/target_tilt.h"
#include "ondos/freshness.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos::auto_controller {

struct AutoControllerAppOptions {
  std::filesystem::path models_dir;
  std::optional<std::filesystem::path> config_path;
  bool load_default_model = true;
  std::optional<AIController> initial_ai_controller;
  bool push_resting_ball = true;   // RestingBallPush, in AI mode
  bool rescue_stuck_ball = false;  // StuckBallRescue
};

class AutoControllerApp {
 public:
  static constexpr std::chrono::milliseconds kStatusPeriod{100};
  static constexpr std::size_t kMaxCachedSamples = 64;
  static constexpr double kInitialMaxTiltFallbackDeg = 10.0;

  using PublishFn = std::function<void(std::string_view topic, const Json& fields)>;
  using ClockFn = std::function<double()>;
  using Options = AutoControllerAppOptions;

  explicit AutoControllerApp(PublishFn publish = {}, ClockFn clock = {}, Options options = {});

  // Publishes initial ai/variables_spec and pid/variables_spec.
  void start();

  void on_game_state(const Delivered<msg::GameState>& msg);
  void on_maze(const Delivered<msg::VisionMaze>& msg);
  void on_distance_map(const Delivered<msg::PlanDistanceMap>& msg);
  void on_platform_state(const Delivered<msg::PlatformState>& msg);
  void on_platform_variables_spec(const msg::VariablesSpec& spec);
  void on_vision_online(bool is_online);
  void on_ball(const Delivered<msg::VisionBall>& msg);
  void on_route(const Delivered<msg::PlanRoute>& msg);
  void on_ai_variables(const Json& msg);
  void on_pid_variables(const Json& msg);

  // Evaluates current controller health/status and publishes ai/status.
  msg::AiStatusMessage tick(std::optional<double> at_s = std::nullopt);

  [[nodiscard]] const Json& ai_settings() const { return ai_values_; }
  [[nodiscard]] const Json& pid_settings() const { return pid_values_; }
  [[nodiscard]] std::optional<double> max_tilt_deg() const { return max_tilt_deg_; }
  [[nodiscard]] std::optional<std::string> model_version() const;

 private:
  struct StatusDecision {
    msg::AiStatus status = msg::AiStatus::kIdle;
    msg::ActiveController active_controller = msg::ActiveController::kNone;
    std::vector<BoardPoint> route_points;
  };

  [[nodiscard]] bool is_between_games() const;
  void reset_controllers();

  void load_persisted_config();
  void save_persisted_config() const;
  bool load_ai_model(const std::optional<std::string>& version, std::string* error_out = nullptr);
  bool apply_model_version(std::string_view version, std::string* error_out = nullptr);

  void publish_ai_variables_spec();
  void publish_pid_variables_spec();
  void publish_reply(const std::optional<std::string>& request_id, msg::ReplyResult result,
                     const std::optional<std::string>& reason = std::nullopt);
  msg::AiStatusMessage publish_status(msg::AiStatus status, msg::ActiveController active_controller,
                                      const std::vector<BoardPoint>& route_points);
  void publish_status_if_changed(msg::AiStatus status, msg::ActiveController active_controller,
                                 const std::vector<BoardPoint>& route_points);

  std::optional<msg::AiStatus> check_game_and_platform(double at_s,
                                                       msg::ActiveController& active_ctrl) const;
  std::optional<msg::AiStatus> check_vision_and_maps(
      double at_s, const Delivered<msg::VisionBall>* ball) const;
  std::optional<msg::AiStatus> check_route_and_model(
      double at_s, msg::ActiveController active_ctrl, const Delivered<msg::VisionBall>& ball,
      const Delivered<msg::PlanRoute>* route) const;
  void resolve_tick_route_pair(const Delivered<msg::VisionBall>& latest_ball,
                               Delivered<msg::VisionBall>& out_ball,
                               std::optional<Delivered<msg::PlanRoute>>& out_route) const;
  StatusDecision evaluate_pair_status(double at_s, const Delivered<msg::VisionBall>& ball,
                                      const Delivered<msg::PlanRoute>& route) const;
  StatusDecision evaluate_tick_status(double at_s) const;

  void try_publish_for_seq(std::int64_t ball_seq, double at_s);
  void run_and_publish_cycle(std::int64_t ball_seq, const Delivered<msg::VisionBall>& ball,
                             const Delivered<msg::PlanRoute>& route,
                             msg::ActiveController active_controller,
                             const std::vector<BoardPoint>& route_points);
  void publish_ai_command(const Delivered<msg::VisionBall>& ball,
                          const Delivered<msg::PlanRoute>& route, const msg::PlatformState& platform,
                          const std::string& maze_id, double max_tilt_deg);
  void publish_pid_command(const Delivered<msg::VisionBall>& ball,
                           const Delivered<msg::PlanRoute>& route, const std::string& maze_id,
                           double max_tilt_deg);
  // The command of the controller, or the shake while the ball is stuck.
  TargetTiltDeg with_rescue(const TargetTiltDeg& command, const Delivered<msg::VisionBall>& ball,
                            const Delivered<msg::PlanRoute>& route, double max_tilt_deg);

  PublishFn publish_;
  ClockFn clock_;
  Options options_;

  Json ai_values_;
  Json pid_values_;
  PIDController pid_;
  OutputShaper ai_shaper_;
  OutputShaper pid_shaper_;
  RestingBallPush resting_ball_push_;
  StuckBallRescue stuck_ball_rescue_;

  struct PendingModelSwitch {
    std::string version;
    std::optional<std::string> request_id;
  };

  std::optional<AIController> ai_controller_;
  std::optional<PendingModelSwitch> pending_model_switch_;

  std::optional<msg::GameState> game_state_;
  Freshness game_freshness_{static_cast<double>(constants::kGameStateMaxAgeMs)};
  std::optional<msg::PlatformState> platform_state_;
  Freshness platform_freshness_{static_cast<double>(constants::kControllerInputMaxAgeMs)};

  std::optional<msg::VisionMaze> maze_;
  std::optional<msg::PlanDistanceMap> distance_map_;
  std::optional<bool> vision_online_;
  std::optional<double> max_tilt_deg_;

  std::deque<Delivered<msg::VisionBall>> balls_by_seq_;
  std::deque<Delivered<msg::PlanRoute>> routes_by_ball_seq_;
  std::optional<Delivered<msg::VisionBall>> latest_ball_;
  std::optional<Delivered<msg::PlanRoute>> latest_route_;
  std::optional<Delivered<msg::VisionBall>> last_matched_ball_;
  std::optional<Delivered<msg::PlanRoute>> last_matched_route_;

  TargetTiltDeg previous_action_{};
  std::optional<double> previous_ball_ts_;
  std::optional<std::int64_t> last_answered_ball_seq_;
  bool controller_fault_ = false;
  std::optional<msg::AiStatus> last_published_status_;
};

}  // namespace ondos::auto_controller
