#include "ondos/auto_controller/auto_controller_app.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <utility>

#include "ondos/auto_controller/action_scaling.h"
#include "ondos/variable_rules.h"

namespace ondos::auto_controller {
namespace {

constexpr double kMsPerS = 1000.0;
constexpr std::string_view kProgramName = "auto_controller";
constexpr std::string_view kMaxTiltVarName = "max_tilt_deg";
constexpr std::string_view kNoModelChoice = "none";
constexpr std::string_view kAiKey = "ai";
constexpr std::string_view kPidKey = "pid";

std::optional<std::string> join_limited(const std::vector<std::string>& limited) {
  if (limited.empty()) {
    return std::nullopt;
  }
  std::string out;
  for (std::size_t i = 0; i < limited.size(); ++i) {
    if (i > 0) {
      out += "; ";
    }
    out += limited[i];
  }
  return out;
}

std::optional<std::string> optional_request_id(const Json& msg) {
  const auto it = msg.find("request_id");
  if (it == msg.end() || !it->is_string()) {
    return std::nullopt;
  }
  return it->get<std::string>();
}

bool is_timestamp_fresh(double timestamp_s, double at_s, double max_age_ms) {
  return (at_s - timestamp_s) * kMsPerS <= max_age_ms;
}

template <typename Item, typename SeqFn>
void cache_by_seq(std::deque<Item>& queue, const Item& entry, SeqFn seq_of) {
  const std::int64_t target_seq = seq_of(entry);
  const auto it = std::find_if(queue.begin(), queue.end(),
                               [&](const Item& item) { return seq_of(item) == target_seq; });
  if (it != queue.end()) {
    queue.erase(it);
  }
  queue.push_back(entry);
  while (queue.size() > AutoControllerApp::kMaxCachedSamples) {
    queue.pop_front();
  }
}

template <typename Item, typename SeqFn>
const Item* find_by_seq(const std::deque<Item>& queue, std::int64_t target_seq, SeqFn seq_of) {
  const auto it = std::find_if(queue.rbegin(), queue.rend(),
                               [&](const Item& item) { return seq_of(item) == target_seq; });
  return it != queue.rend() ? &(*it) : nullptr;
}

std::int64_t ball_seq_of(const Delivered<msg::VisionBall>& ball) {
  return static_cast<std::int64_t>(ball.envelope.seq);
}

std::int64_t route_seq_of(const Delivered<msg::PlanRoute>& route) {
  return route.message.ball_seq;
}

PidGains pid_gains_from_json(const Json& values) {
  PidGains gains;
  gains.pid_kp_deg_per_mm = values.at("pid_kp_deg_per_mm").get<double>();
  gains.pid_ki_deg_per_mm_per_s = values.at("pid_ki_deg_per_mm_per_s").get<double>();
  gains.pid_kd_deg_per_mm_s = values.at("pid_kd_deg_per_mm_s").get<double>();
  gains.pid_integral_limit_deg = values.at("pid_integral_limit_deg").get<double>();
  return gains;
}

msg::ActiveController active_controller_for_mode(msg::Mode mode) {
  if (mode == msg::Mode::kAi) {
    return msg::ActiveController::kAi;
  }
  if (mode == msg::Mode::kSimple) {
    return msg::ActiveController::kPid;
  }
  return msg::ActiveController::kNone;
}

}  // namespace

AutoControllerApp::AutoControllerApp(PublishFn publish, ClockFn clock, Options options)
    : publish_(std::move(publish)),
      clock_(clock ? std::move(clock) : ClockFn([]() { return 0.0; })),
      options_(std::move(options)),
      ai_values_(ondos::default_variables(kAiKey)),
      pid_values_(ondos::default_variables(kPidKey)),
      pid_(pid_gains_from_json(pid_values_), kInitialMaxTiltFallbackDeg) {
  load_persisted_config();
  pid_.set_gains(pid_gains_from_json(pid_values_));

  if (options_.initial_ai_controller.has_value()) {
    ai_controller_ = std::move(options_.initial_ai_controller);
    if (ai_controller_->is_loaded()) {
      if (const auto version = ai_controller_->model_version(); version.has_value()) {
        ai_values_["model_version"] = *version;
      }
    }
  } else if (options_.load_default_model) {
    const std::string configured_version = ai_values_.at("model_version").get<std::string>();
    if (configured_version != kNoModelChoice) {
      std::string load_error;
      if (!load_ai_model(configured_version, &load_error)) {
        std::cerr << "auto_controller: saved model_version '" << configured_version
                  << "' could not be loaded (" << load_error << "); resetting to none\n";
        ai_values_["model_version"] = std::string(kNoModelChoice);
      }
    } else {
      load_ai_model(std::nullopt);
    }
  }
}

std::optional<std::string> AutoControllerApp::model_version() const {
  if (ai_controller_.has_value()) {
    return ai_controller_->model_version();
  }
  return std::nullopt;
}

void AutoControllerApp::start() {
  publish_ai_variables_spec();
  publish_pid_variables_spec();
}

void AutoControllerApp::on_game_state(const Delivered<msg::GameState>& msg) {
  const bool changed_game =
      game_state_.has_value() &&
      (game_state_->game_id != msg.message.game_id || game_state_->mode != msg.message.mode ||
       game_state_->maze_id != msg.message.maze_id);

  game_state_ = msg.message;
  game_freshness_.mark(msg.envelope.timestamp_s);

  if (game_state_->state != msg::State::kPlaying || changed_game) {
    reset_controllers();
    controller_fault_ = false;
    if (changed_game) {
      last_matched_ball_.reset();
      last_matched_route_.reset();
    }
  }

  if (pending_model_switch_.has_value() &&
      (game_state_->state == msg::State::kSetup || game_state_->state == msg::State::kReady)) {
    const PendingModelSwitch pending = std::move(*pending_model_switch_);
    pending_model_switch_.reset();
    std::string load_error;
    if (apply_model_version(pending.version, &load_error)) {
      save_persisted_config();
      publish_ai_variables_spec();
      publish_reply(pending.request_id, msg::ReplyResult::kDone);
    } else {
      publish_reply(pending.request_id, msg::ReplyResult::kFailed, load_error);
    }
  }
}

void AutoControllerApp::on_maze(const Delivered<msg::VisionMaze>& msg) {
  const bool changed = !maze_.has_value() || maze_->maze_id != msg.message.maze_id ||
                       maze_->target_cell != msg.message.target_cell;
  maze_ = msg.message;
  if (changed) {
    routes_by_ball_seq_.clear();
    latest_route_.reset();
    last_matched_ball_.reset();
    last_matched_route_.reset();
    controller_fault_ = false;
    reset_controllers();
  }
}

void AutoControllerApp::on_distance_map(const Delivered<msg::PlanDistanceMap>& msg) {
  distance_map_ = msg.message;
}

void AutoControllerApp::on_platform_state(const Delivered<msg::PlatformState>& msg) {
  platform_state_ = msg.message;
  platform_freshness_.mark(msg.envelope.timestamp_s);
  if (platform_state_->is_e_stop || platform_state_->fault != msg::Fault::kNone) {
    reset_controllers();
  }
}

void AutoControllerApp::on_platform_variables_spec(const msg::VariablesSpec& spec) {
  for (const msg::VariableSpecEntry& item : spec.variables) {
    if (item.name == kMaxTiltVarName && item.value.is_number() && !item.value.is_boolean()) {
      const double value = item.value.get<double>();
      if (std::isfinite(value) && value >= 0.0) {
        max_tilt_deg_ = value;
      }
      return;
    }
  }
}

void AutoControllerApp::on_vision_online(bool is_online) {
  vision_online_ = is_online;
  if (!is_online) {
    reset_controllers();
  }
}

void AutoControllerApp::on_ball(const Delivered<msg::VisionBall>& msg) {
  const auto seq = ball_seq_of(msg);
  latest_ball_ = msg;
  cache_by_seq(balls_by_seq_, msg, ball_seq_of);
  if (!msg.message.is_visible) {
    reset_controllers();
    return;
  }
  try_publish_for_seq(seq, clock_());
}

void AutoControllerApp::on_route(const Delivered<msg::PlanRoute>& msg) {
  latest_route_ = msg;
  cache_by_seq(routes_by_ball_seq_, msg, route_seq_of);
  try_publish_for_seq(msg.message.ball_seq, clock_());
}

void AutoControllerApp::on_ai_variables(const Json& msg) {
  if (!msg.is_object()) {
    return;
  }
  const std::optional<std::string> request_id = optional_request_id(msg);
  const ondos::VariableChanges changes = ondos::check_variable_changes(kAiKey, msg);
  if (changes.is_rejected()) {
    publish_reply(request_id, msg::ReplyResult::kRejected, changes.rejection);
    return;
  }

  std::optional<std::string> requested_model;
  bool model_deferred = false;
  if (const auto model_it = changes.values.find("model_version");
      model_it != changes.values.end() && model_it->is_string()) {
    requested_model = model_it->get<std::string>();
    if (*requested_model != kNoModelChoice) {
      const std::vector<std::string> versions = list_model_versions(options_.models_dir);
      if (std::find(versions.begin(), versions.end(), *requested_model) == versions.end()) {
        publish_reply(request_id, msg::ReplyResult::kRejected,
                      "unknown model_version: " + *requested_model);
        return;
      }
    }
    if (is_between_games()) {
      std::string load_error;
      if (!apply_model_version(*requested_model, &load_error)) {
        publish_reply(request_id, msg::ReplyResult::kFailed, load_error);
        return;
      }
    } else {
      if (pending_model_switch_.has_value()) {
        publish_reply(pending_model_switch_->request_id, msg::ReplyResult::kFailed,
                      std::string("superseded by newer model_version request"));
      }
      pending_model_switch_ = PendingModelSwitch{*requested_model, request_id};
      model_deferred = true;
    }
  }

  bool changed = requested_model.has_value();
  for (const auto& [name, value] : changes.values.items()) {
    if (name == "model_version") {
      continue;
    }
    ai_values_[name] = value;
    changed = true;
  }

  if (changed) {
    save_persisted_config();
    publish_ai_variables_spec();
  }
  std::vector<std::string> notes = changes.limited;
  if (model_deferred) {
    notes.emplace_back("model_version applied at the next game");
    publish_reply(request_id, msg::ReplyResult::kAccepted, join_limited(notes));
  } else {
    publish_reply(request_id, msg::ReplyResult::kDone, join_limited(notes));
  }
}

void AutoControllerApp::on_pid_variables(const Json& msg) {
  if (!msg.is_object()) {
    return;
  }
  const std::optional<std::string> request_id = optional_request_id(msg);
  const ondos::VariableChanges changes = ondos::check_variable_changes(kPidKey, msg);
  if (changes.is_rejected()) {
    publish_reply(request_id, msg::ReplyResult::kRejected, changes.rejection);
    return;
  }

  bool changed = false;
  for (const auto& [name, value] : changes.values.items()) {
    pid_values_[name] = value;
    changed = true;
  }
  if (changed) {
    pid_.set_gains(pid_gains_from_json(pid_values_));
    save_persisted_config();
    publish_pid_variables_spec();
  }
  publish_reply(request_id, msg::ReplyResult::kDone, join_limited(changes.limited));
}

msg::AiStatusMessage AutoControllerApp::tick(std::optional<double> at_s) {
  const double now = at_s.has_value() ? *at_s : clock_();
  const StatusDecision decision = evaluate_tick_status(now);
  if (decision.status != msg::AiStatus::kActive) {
    reset_controllers();
  }
  return publish_status(decision.status, decision.active_controller, decision.route_points);
}

bool AutoControllerApp::is_between_games() const {
  return !game_state_.has_value() || game_state_->state == msg::State::kSetup ||
         game_state_->state == msg::State::kReady;
}

void AutoControllerApp::reset_controllers() {
  pid_.reset();
  ai_shaper_.reset();
  pid_shaper_.reset();
  resting_ball_push_.reset();
  stuck_ball_rescue_.reset();
  previous_action_ = {};
  previous_ball_ts_.reset();
}

void AutoControllerApp::load_persisted_config() {
  if (!options_.config_path.has_value()) {
    return;
  }
  std::error_code ec;
  if (!std::filesystem::exists(*options_.config_path, ec)) {
    return;
  }
  std::ifstream input(*options_.config_path);
  if (!input.is_open()) {
    std::cerr << "auto_controller: failed to open config file: " << *options_.config_path << '\n';
    return;
  }
  const Json doc = Json::parse(input, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object()) {
    std::cerr << "auto_controller: ignoring invalid config file: " << *options_.config_path << '\n';
    return;
  }

  auto merge_group = [](std::string_view key, const Json& group_doc, Json& target) {
    if (!group_doc.is_object()) {
      return;
    }
    const VariableChanges changes = ondos::check_variable_changes(key, group_doc);
    if (!changes.is_rejected()) {
      for (const auto& [name, value] : changes.values.items()) {
        target[name] = value;
      }
    }
  };

  if (doc.contains("ai")) {
    merge_group(kAiKey, doc["ai"], ai_values_);
  }
  if (doc.contains("pid")) {
    merge_group(kPidKey, doc["pid"], pid_values_);
  }
}

void AutoControllerApp::save_persisted_config() const {
  if (!options_.config_path.has_value()) {
    return;
  }
  try {
    const std::filesystem::path& path = *options_.config_path;
    if (path.has_parent_path()) {
      std::filesystem::create_directories(path.parent_path());
    }
    std::filesystem::path tmp = path;
    tmp += ".tmp";
    {
      std::ofstream out(tmp);
      if (!out.is_open()) {
        std::cerr << "auto_controller: failed to open config file for write: " << tmp << '\n';
        return;
      }
      Json doc = Json::object();
      doc["ai"] = ai_values_;
      doc["pid"] = pid_values_;
      out << doc.dump(2) << '\n';
      out.flush();
      if (!out) {
        std::cerr << "auto_controller: failed writing config file: " << tmp << '\n';
        return;
      }
    }
    std::filesystem::rename(tmp, path);
  } catch (const std::exception& exc) {
    std::cerr << "auto_controller: failed persisting config: " << exc.what() << '\n';
  }
}

bool AutoControllerApp::load_ai_model(const std::optional<std::string>& version,
                                      std::string* error_out) {
  try {
    AIController candidate =
        ai_controller_.has_value() ? *ai_controller_ : AIController(options_.models_dir);
    candidate.load(version);
    ai_controller_ = std::move(candidate);
    if (const auto loaded_version = ai_controller_->model_version(); loaded_version.has_value()) {
      ai_values_["model_version"] = *loaded_version;
    }
    return true;
  } catch (const std::exception& exc) {
    if (error_out != nullptr) {
      *error_out = exc.what();
    }
    return false;
  }
}

bool AutoControllerApp::apply_model_version(std::string_view version, std::string* error_out) {
  if (version == kNoModelChoice) {
    ai_controller_.reset();
    ai_values_["model_version"] = std::string(kNoModelChoice);
    controller_fault_ = false;
    return true;
  }
  if (!load_ai_model(std::string(version), error_out)) {
    return false;
  }
  controller_fault_ = false;
  return true;
}

void AutoControllerApp::publish_ai_variables_spec() {
  if (!publish_) {
    return;
  }
  msg::VariablesSpec spec = ondos::build_variables_spec(kAiKey, ai_values_);
  std::vector<std::string> versions = list_model_versions(options_.models_dir);
  const std::string current = ai_values_.at("model_version").get<std::string>();
  if (current != kNoModelChoice &&
      std::find(versions.begin(), versions.end(), current) == versions.end()) {
    versions.push_back(current);
  }
  if (versions.empty()) {
    versions.emplace_back(kNoModelChoice);
  }

  for (msg::VariableSpecEntry& entry : spec.variables) {
    if (entry.name == "model_version") {
      std::vector<Json> choices;
      choices.reserve(versions.size());
      for (const std::string& ver : versions) {
        choices.emplace_back(ver);
      }
      entry.choices = std::move(choices);
      entry.default_value = Json(versions.back());
      break;
    }
  }
  publish_(topics::variables_spec(kAiKey), ondos::message_fields(spec));
}

void AutoControllerApp::publish_pid_variables_spec() {
  if (!publish_) {
    return;
  }
  const msg::VariablesSpec spec = ondos::build_variables_spec(kPidKey, pid_values_);
  publish_(topics::variables_spec(kPidKey), ondos::message_fields(spec));
}

void AutoControllerApp::publish_reply(const std::optional<std::string>& request_id,
                                      msg::ReplyResult result,
                                      const std::optional<std::string>& reason) {
  if (!publish_ || !request_id.has_value()) {
    return;
  }
  msg::SysReply reply;
  reply.request_id = *request_id;
  reply.result = result;
  reply.reason = reason;
  publish_(topics::sys_reply(kProgramName), ondos::message_fields(reply));
}

msg::AiStatusMessage AutoControllerApp::publish_status(msg::AiStatus status,
                                                       msg::ActiveController active_controller,
                                                       const std::vector<BoardPoint>& route_points) {
  msg::AiStatusMessage payload;
  payload.active_controller = active_controller;
  payload.status = status;
  if (active_controller == msg::ActiveController::kAi && ai_controller_.has_value()) {
    payload.policy = ai_controller_->policy();
    payload.model_version = ai_controller_->model_version();
  }
  if (status == msg::AiStatus::kActive) {
    payload.target_points_mm = route_points;
  }

  last_published_status_ = status;
  if (publish_) {
    publish_(topics::kAiStatus, ondos::message_fields(payload));
  }
  return payload;
}

void AutoControllerApp::publish_status_if_changed(msg::AiStatus status,
                                                  msg::ActiveController active_controller,
                                                  const std::vector<BoardPoint>& route_points) {
  if (!last_published_status_.has_value() || *last_published_status_ != status) {
    publish_status(status, active_controller, route_points);
  }
}

std::optional<msg::AiStatus> AutoControllerApp::check_game_and_platform(
    double at_s, msg::ActiveController& active_ctrl) const {
  if (!game_state_.has_value() || !game_freshness_.is_fresh(at_s)) {
    active_ctrl = msg::ActiveController::kNone;
    return msg::AiStatus::kStaleGame;
  }
  if (game_state_->state == msg::State::kEStop) {
    active_ctrl = msg::ActiveController::kNone;
    return msg::AiStatus::kEStop;
  }
  active_ctrl = active_controller_for_mode(game_state_->mode);
  if (game_state_->state != msg::State::kPlaying || active_ctrl == msg::ActiveController::kNone) {
    active_ctrl = msg::ActiveController::kNone;
    return msg::AiStatus::kIdle;
  }
  if (!platform_state_.has_value() || !platform_freshness_.is_fresh(at_s) ||
      !max_tilt_deg_.has_value()) {
    return msg::AiStatus::kStalePlatform;
  }
  if (platform_state_->is_e_stop) {
    return msg::AiStatus::kEStop;
  }
  if (platform_state_->fault != msg::Fault::kNone) {
    return msg::AiStatus::kFault;
  }
  return std::nullopt;
}

std::optional<msg::AiStatus> AutoControllerApp::check_vision_and_maps(
    double at_s, const Delivered<msg::VisionBall>* ball) const {
  const double max_age_ms = static_cast<double>(constants::kControllerInputMaxAgeMs);
  if ((vision_online_.has_value() && !*vision_online_) || ball == nullptr ||
      !is_timestamp_fresh(ball->envelope.timestamp_s, at_s, max_age_ms) || !ball->message.is_visible) {
    return msg::AiStatus::kBallLost;
  }
  if (!game_state_.has_value() || !game_state_->maze_id.has_value() || !maze_.has_value() ||
      !distance_map_.has_value() || maze_->maze_id != *game_state_->maze_id ||
      distance_map_->maze_id != *game_state_->maze_id ||
      distance_map_->target_cell != maze_->target_cell) {
    return msg::AiStatus::kNoMaze;
  }
  return std::nullopt;
}

std::optional<msg::AiStatus> AutoControllerApp::check_route_and_model(
    double at_s, msg::ActiveController active_ctrl, const Delivered<msg::VisionBall>& ball,
    const Delivered<msg::PlanRoute>* route) const {
  const double max_age_ms = static_cast<double>(constants::kControllerInputMaxAgeMs);
  const auto& active_maze_id = game_state_->maze_id;
  if (route == nullptr || !is_timestamp_fresh(route->envelope.timestamp_s, at_s, max_age_ms) ||
      !active_maze_id.has_value() || route->message.maze_id != *active_maze_id ||
      route->message.target_cell != maze_->target_cell ||
      route->message.ball_seq != static_cast<std::int64_t>(ball.envelope.seq) ||
      route->message.status != msg::RouteStatus::kValid ||
      route->message.target_points_mm.empty()) {
    return msg::AiStatus::kNoPath;
  }
  if (active_ctrl == msg::ActiveController::kAi &&
      (!ai_controller_.has_value() || !ai_controller_->is_loaded())) {
    return msg::AiStatus::kNoModel;
  }
  return std::nullopt;
}

void AutoControllerApp::resolve_tick_route_pair(
    const Delivered<msg::VisionBall>& latest_ball, Delivered<msg::VisionBall>& out_ball,
    std::optional<Delivered<msg::PlanRoute>>& out_route) const {
  if (const auto* matched = find_by_seq(routes_by_ball_seq_, ball_seq_of(latest_ball), route_seq_of)) {
    out_ball = latest_ball;
    out_route = *matched;
    return;
  }
  if (last_matched_ball_.has_value() && last_matched_route_.has_value()) {
    out_ball = *last_matched_ball_;
    out_route = *last_matched_route_;
    return;
  }
  out_ball = latest_ball;
  out_route = latest_route_;
}

AutoControllerApp::StatusDecision AutoControllerApp::evaluate_pair_status(
    double at_s, const Delivered<msg::VisionBall>& ball,
    const Delivered<msg::PlanRoute>& route) const {
  StatusDecision decision;
  if (const auto err = check_game_and_platform(at_s, decision.active_controller)) {
    decision.status = *err;
    return decision;
  }
  if (const auto err = check_vision_and_maps(at_s, &ball)) {
    decision.status = *err;
    return decision;
  }
  if (const auto err = check_route_and_model(at_s, decision.active_controller, ball, &route)) {
    decision.status = *err;
    return decision;
  }
  decision.status = msg::AiStatus::kActive;
  decision.route_points = route.message.target_points_mm;
  return decision;
}

AutoControllerApp::StatusDecision AutoControllerApp::evaluate_tick_status(double at_s) const {
  StatusDecision decision;
  if (const auto err = check_game_and_platform(at_s, decision.active_controller)) {
    decision.status = *err;
    return decision;
  }
  const Delivered<msg::VisionBall>* latest_ptr = latest_ball_.has_value() ? &(*latest_ball_) : nullptr;
  if (const auto err = check_vision_and_maps(at_s, latest_ptr)) {
    decision.status = *err;
    return decision;
  }

  Delivered<msg::VisionBall> pair_ball;
  std::optional<Delivered<msg::PlanRoute>> pair_route;
  resolve_tick_route_pair(*latest_ball_, pair_ball, pair_route);
  const Delivered<msg::PlanRoute>* route_ptr = pair_route.has_value() ? &(*pair_route) : nullptr;
  if (const auto err =
          check_route_and_model(at_s, decision.active_controller, pair_ball, route_ptr)) {
    decision.status = *err;
    return decision;
  }
  if (controller_fault_) {
    decision.status = msg::AiStatus::kFault;
    return decision;
  }
  decision.status = msg::AiStatus::kActive;
  decision.route_points = pair_route->message.target_points_mm;
  return decision;
}

void AutoControllerApp::try_publish_for_seq(std::int64_t ball_seq, double at_s) {
  if (last_answered_ball_seq_.has_value() && *last_answered_ball_seq_ == ball_seq) {
    return;
  }
  const Delivered<msg::VisionBall>* ball = find_by_seq(balls_by_seq_, ball_seq, ball_seq_of);
  const Delivered<msg::PlanRoute>* route = find_by_seq(routes_by_ball_seq_, ball_seq, route_seq_of);
  if (ball == nullptr || route == nullptr) {
    return;
  }
  const Delivered<msg::VisionBall> matched_ball = *ball;
  const Delivered<msg::PlanRoute> matched_route = *route;
  last_matched_ball_ = matched_ball;
  last_matched_route_ = matched_route;

  const StatusDecision decision = evaluate_pair_status(at_s, matched_ball, matched_route);
  if (decision.status != msg::AiStatus::kActive) {
    reset_controllers();
    publish_status_if_changed(decision.status, decision.active_controller, {});
    return;
  }
  run_and_publish_cycle(ball_seq, matched_ball, matched_route, decision.active_controller,
                        decision.route_points);
}

void AutoControllerApp::run_and_publish_cycle(std::int64_t ball_seq,
                                              const Delivered<msg::VisionBall>& ball,
                                              const Delivered<msg::PlanRoute>& route,
                                              msg::ActiveController active_controller,
                                              const std::vector<BoardPoint>& route_points) {
  const std::string& maze_id = *game_state_->maze_id;
  const double max_tilt_deg = *max_tilt_deg_;
  try {
    if (active_controller == msg::ActiveController::kAi) {
      publish_ai_command(ball, route, *platform_state_, maze_id, max_tilt_deg);
    } else if (active_controller == msg::ActiveController::kPid) {
      publish_pid_command(ball, route, maze_id, max_tilt_deg);
    }
    controller_fault_ = false;
    last_answered_ball_seq_ = ball_seq;
    publish_status_if_changed(msg::AiStatus::kActive, active_controller, route_points);
  } catch (const std::exception& exc) {
    if (!controller_fault_) {
      std::cerr << "auto_controller: dropping invalid controller cycle for seq " << ball_seq << ": "
                << exc.what() << '\n';
    }
    controller_fault_ = true;
    reset_controllers();
    publish_status_if_changed(msg::AiStatus::kFault, active_controller, {});
  }
}

void AutoControllerApp::publish_ai_command(const Delivered<msg::VisionBall>& ball,
                                           const Delivered<msg::PlanRoute>& route,
                                           const msg::PlatformState& platform,
                                           const std::string& maze_id, double max_tilt_deg) {
  const Observation obs = ai_controller_->observation_builder().build(
      ball.message, platform, previous_action_, route.message.target_points_mm);
  const NormalizedAction raw_action = ai_controller_->act(obs);
  const double tilt_scale_pct = ai_values_.at("tilt_scale_pct").get<double>();
  const double action_smoothing_pct = ai_values_.at("action_smoothing_pct").get<double>();

  const TargetTiltDeg scaled = to_target_tilt_deg(raw_action, max_tilt_deg, tilt_scale_pct);
  const TargetTiltDeg shaped =
      ai_shaper_.shape(scaled, OutputLimits{max_tilt_deg, action_smoothing_pct});
  if (!std::isfinite(shaped.target_tilt_x_deg) || !std::isfinite(shaped.target_tilt_y_deg)) {
    throw std::invalid_argument("non-finite shaped AI tilt");
  }
  // tilt_scale_pct limits the push too: the operator lowered the tilt on purpose.
  const TargetTiltDeg pushed =
      options_.push_resting_ball
          ? resting_ball_push_.apply(shaped, ball.message, route.message.target_points_mm,
                                     ball.envelope.timestamp_s, max_tilt_deg * tilt_scale_pct / 100.0)
          : shaped;
  const TargetTiltDeg tilt = with_rescue(pushed, ball, route, max_tilt_deg);
  previous_action_ = tilt;

  if (publish_) {
    msg::AiTargetTilt cmd;
    cmd.target_tilt_x_deg = tilt.target_tilt_x_deg;
    cmd.target_tilt_y_deg = tilt.target_tilt_y_deg;
    cmd.model_version = ai_controller_->model_version().value_or("");
    cmd.ball_seq = static_cast<std::int64_t>(ball.envelope.seq);
    cmd.maze_id = maze_id;
    publish_(topics::kAiTargetTilt, ondos::message_fields(cmd));
  }
}

void AutoControllerApp::publish_pid_command(const Delivered<msg::VisionBall>& ball,
                                            const Delivered<msg::PlanRoute>& route,
                                            const std::string& maze_id, double max_tilt_deg) {
  const std::optional<double> dt_s =
      previous_ball_ts_.has_value()
          ? std::optional<double>(ball.envelope.timestamp_s - *previous_ball_ts_)
          : std::nullopt;
  pid_.set_max_tilt_deg(max_tilt_deg);
  const TargetTiltDeg raw_tilt =
      pid_.compute(ball.message, route.message.target_points_mm.front(), dt_s);
  const TargetTiltDeg shaped = pid_shaper_.shape(raw_tilt, OutputLimits{max_tilt_deg, std::nullopt});
  if (!std::isfinite(shaped.target_tilt_x_deg) || !std::isfinite(shaped.target_tilt_y_deg)) {
    throw std::invalid_argument("non-finite shaped PID tilt");
  }
  previous_ball_ts_ = ball.envelope.timestamp_s;
  const TargetTiltDeg tilt = with_rescue(shaped, ball, route, max_tilt_deg);

  if (publish_) {
    msg::ControlTargetTilt cmd;
    cmd.target_tilt_x_deg = tilt.target_tilt_x_deg;
    cmd.target_tilt_y_deg = tilt.target_tilt_y_deg;
    cmd.ball_seq = static_cast<std::int64_t>(ball.envelope.seq);
    cmd.maze_id = maze_id;
    publish_(topics::kControlTargetTilt, ondos::message_fields(cmd));
  }
}

TargetTiltDeg AutoControllerApp::with_rescue(const TargetTiltDeg& command,
                                             const Delivered<msg::VisionBall>& ball,
                                             const Delivered<msg::PlanRoute>& route,
                                             double max_tilt_deg) {
  if (!options_.rescue_stuck_ball) {
    return command;
  }
  const bool was_shaking = stuck_ball_rescue_.is_shaking();
  const std::optional<TargetTiltDeg> shake = stuck_ball_rescue_.command(
      ball.message, route.message.target_points_mm, ball.envelope.timestamp_s, max_tilt_deg);
  if (shake.has_value() && !was_shaking) {
    std::cerr << "auto_controller: the ball is stuck at (" << ball.message.x_mm << ", "
              << ball.message.y_mm << ") mm, shaking the plate\n";
  }
  return shake.value_or(command);
}

}  // namespace ondos::auto_controller
