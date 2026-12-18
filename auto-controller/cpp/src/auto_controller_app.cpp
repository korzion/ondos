#include "ondos/auto_controller/auto_controller_app.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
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

bool is_finite_number(const Json& value) {
  return value.is_number() && !value.is_boolean() && std::isfinite(value.get<double>());
}

std::optional<std::string> get_string(const Json& obj, std::string_view key) {
  auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_string()) {
    return std::nullopt;
  }
  return it->get<std::string>();
}

std::optional<double> get_finite_double(const Json& obj, std::string_view key) {
  auto it = obj.find(std::string(key));
  if (it == obj.end() || !is_finite_number(*it)) {
    return std::nullopt;
  }
  return it->get<double>();
}

std::optional<bool> get_bool(const Json& obj, std::string_view key) {
  auto it = obj.find(std::string(key));
  if (it == obj.end() || !it->is_boolean()) {
    return std::nullopt;
  }
  return it->get<bool>();
}

std::optional<std::int64_t> get_int64(const Json& obj, std::string_view key) {
  auto it = obj.find(std::string(key));
  if (it == obj.end() || it->is_boolean()) {
    return std::nullopt;
  }
  if (it->is_number_integer()) {
    return it->get<std::int64_t>();
  }
  if (it->is_number_float()) {
    const double v = it->get<double>();
    if (std::isfinite(v) && std::trunc(v) == v) {
      return static_cast<std::int64_t>(v);
    }
  }
  return std::nullopt;
}

bool parse_optional_cell(const Json& obj, std::string_view key, std::optional<Cell>& out) {
  auto it = obj.find(std::string(key));
  if (it == obj.end() || it->is_null()) {
    out = std::nullopt;
    return true;
  }
  if (!it->is_object()) {
    return false;
  }
  const auto row = get_int64(*it, "row");
  const auto col = get_int64(*it, "col");
  if (!row.has_value() || !col.has_value()) {
    return false;
  }
  out = Cell{static_cast<int>(*row), static_cast<int>(*col)};
  return true;
}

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

bool is_replay(const Json& msg) {
  const auto writer = get_string(msg, "writer");
  return writer.has_value() && *writer == msg::to_string(msg::Writer::kReplay);
}

bool is_timestamp_fresh(double timestamp_s, double at_s, double max_age_ms) {
  return (at_s - timestamp_s) * kMsPerS <= max_age_ms;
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

std::optional<double> extract_max_tilt_deg(const Json& spec_msg) {
  auto it = spec_msg.find("variables");
  if (it == spec_msg.end() || !it->is_array()) {
    return std::nullopt;
  }
  for (const Json& item : *it) {
    if (!item.is_object()) {
      continue;
    }
    const auto name = get_string(item, "name");
    if (!name.has_value() || *name != kMaxTiltVarName) {
      continue;
    }
    const auto value = get_finite_double(item, "value");
    if (value.has_value() && *value >= 0.0) {
      return value;
    }
  }
  return std::nullopt;
}

std::optional<std::vector<BoardPoint>> parse_target_points(const Json& msg) {
  auto it = msg.find("target_points_mm");
  if (it == msg.end() || !it->is_array()) {
    return std::vector<BoardPoint>{};
  }
  std::vector<BoardPoint> points;
  points.reserve(it->size());
  for (const Json& entry : *it) {
    if (!entry.is_array() || entry.size() != 2 || !is_finite_number(entry[0]) ||
        !is_finite_number(entry[1])) {
      return std::nullopt;
    }
    points.push_back(BoardPoint{entry[0].get<double>(), entry[1].get<double>()});
  }
  return points;
}

}  // namespace

AutoControllerApp::AutoControllerApp(PublishFn publish, ClockFn clock, Options options)
    : publish_(std::move(publish)),
      clock_(std::move(clock)),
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
    const auto configured_version = get_string(ai_values_, "model_version");
    if (configured_version.has_value() && *configured_version != kNoModelChoice) {
      if (!load_ai_model(*configured_version)) {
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

void AutoControllerApp::on_message(std::string_view topic, const Json& msg) {
  if (topic == topics::kVisionBall) {
    on_ball(msg);
  } else if (topic == topics::kVisionMaze) {
    on_maze(msg);
  } else if (topic == topics::kPlanDistanceMap) {
    on_distance_map(msg);
  } else if (topic == topics::kPlanRoute) {
    on_route(msg);
  } else if (topic == topics::kPlatformState) {
    on_platform_state(msg);
  } else if (topic == topics::kGameState) {
    on_game_state(msg);
  } else if (topic == topics::variables_spec("platform")) {
    on_platform_variables_spec(msg);
  } else if (topic == topics::cs_variables(kAiKey)) {
    on_ai_variables(msg);
  } else if (topic == topics::cs_variables(kPidKey)) {
    on_pid_variables(msg);
  } else if (topic == topics::sys_online("vision")) {
    on_vision_online(msg);
  }
}

void AutoControllerApp::on_game_state(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto ts = get_finite_double(msg, "timestamp_s");
  const auto state_str = get_string(msg, "state");
  const auto mode_str = get_string(msg, "mode");
  if (!state_str.has_value() || !mode_str.has_value()) {
    return;
  }
  msg::GameState parsed;
  if (!msg::from_string(*state_str, parsed.state) || !msg::from_string(*mode_str, parsed.mode)) {
    return;
  }
  parsed.game_id = get_string(msg, "game_id");
  parsed.maze_id = get_string(msg, "maze_id");

  const bool changed_game =
      game_state_.has_value() &&
      (game_state_->game_id != parsed.game_id || game_state_->mode != parsed.mode ||
       game_state_->maze_id != parsed.maze_id);

  game_state_ = std::move(parsed);
  if (ts.has_value()) {
    game_freshness_.mark(*ts);
  } else {
    game_freshness_.forget();
  }

  if (game_state_->state != msg::State::kPlaying || changed_game) {
    reset_controllers();
    controller_fault_ = false;
    if (changed_game) {
      last_matched_ball_.reset();
      last_matched_route_.reset();
    }
  }

  if (pending_model_version_.has_value() &&
      (game_state_->state == msg::State::kSetup || game_state_->state == msg::State::kReady)) {
    const std::string pending = *pending_model_version_;
    pending_model_version_.reset();
    if (apply_model_version(pending)) {
      save_persisted_config();
      publish_ai_variables_spec();
    }
  }
}

void AutoControllerApp::on_maze(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto maze_id = get_string(msg, "maze_id");
  if (!maze_id.has_value()) {
    return;
  }
  std::optional<Cell> target_cell;
  if (!parse_optional_cell(msg, "target_cell", target_cell)) {
    return;
  }

  const bool changed = !maze_.has_value() || maze_->maze_id != *maze_id || maze_->target_cell != target_cell;
  maze_ = CachedMaze{*maze_id, target_cell};
  if (changed) {
    routes_by_ball_seq_.clear();
    latest_route_.reset();
    last_matched_ball_.reset();
    last_matched_route_.reset();
    controller_fault_ = false;
    reset_controllers();
  }
}

void AutoControllerApp::on_distance_map(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto maze_id = get_string(msg, "maze_id");
  if (!maze_id.has_value()) {
    return;
  }
  std::optional<Cell> target_cell;
  if (!parse_optional_cell(msg, "target_cell", target_cell)) {
    return;
  }
  distance_map_ = CachedDistanceMap{*maze_id, target_cell};
}

void AutoControllerApp::on_platform_state(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto ts = get_finite_double(msg, "timestamp_s");
  const auto fault_str = get_string(msg, "fault");
  const auto is_e_stop = get_bool(msg, "is_e_stop");
  if (!fault_str.has_value() || !is_e_stop.has_value()) {
    return;
  }
  msg::PlatformState parsed;
  if (!msg::from_string(*fault_str, parsed.fault)) {
    return;
  }
  parsed.is_e_stop = *is_e_stop;
  if (const auto tilt_x = get_finite_double(msg, "tilt_x_deg")) {
    parsed.tilt_x_deg = *tilt_x;
  }
  if (const auto tilt_y = get_finite_double(msg, "tilt_y_deg")) {
    parsed.tilt_y_deg = *tilt_y;
  }

  platform_state_ = parsed;
  if (ts.has_value()) {
    platform_freshness_.mark(*ts);
  } else {
    platform_freshness_.forget();
  }
  if (platform_state_->is_e_stop || platform_state_->fault != msg::Fault::kNone) {
    reset_controllers();
  }
}

void AutoControllerApp::on_platform_variables_spec(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  if (const auto max_tilt = extract_max_tilt_deg(msg)) {
    max_tilt_deg_ = *max_tilt;
  }
}

void AutoControllerApp::on_vision_online(const Json& msg) {
  if (!msg.is_boolean()) {
    return;
  }
  const bool online = msg.get<bool>();
  vision_online_ = online;
  if (!online) {
    reset_controllers();
  }
}

void AutoControllerApp::on_ball(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto seq = get_int64(msg, "seq");
  const auto ts = get_finite_double(msg, "timestamp_s");
  const auto is_visible = get_bool(msg, "is_visible");
  const auto x_mm = get_finite_double(msg, "x_mm");
  const auto y_mm = get_finite_double(msg, "y_mm");
  const auto vx = get_finite_double(msg, "vx_mm_s");
  const auto vy = get_finite_double(msg, "vy_mm_s");
  if (!seq.has_value() || !ts.has_value() || !is_visible.has_value() || !x_mm.has_value() ||
      !y_mm.has_value() || !vx.has_value() || !vy.has_value()) {
    return;
  }

  CachedBall entry;
  entry.seq = *seq;
  entry.timestamp_s = *ts;
  entry.msg.x_mm = *x_mm;
  entry.msg.y_mm = *y_mm;
  entry.msg.vx_mm_s = *vx;
  entry.msg.vy_mm_s = *vy;
  entry.msg.is_visible = *is_visible;

  latest_ball_ = entry;
  cache_ball(balls_by_seq_, entry);
  if (!entry.msg.is_visible) {
    reset_controllers();
    return;
  }
  try_publish_for_seq(entry.seq, clock_());
}

void AutoControllerApp::on_route(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto ball_seq = get_int64(msg, "ball_seq");
  const auto ts = get_finite_double(msg, "timestamp_s");
  const auto status_str = get_string(msg, "status");
  const auto points = parse_target_points(msg);
  if (!ball_seq.has_value() || !ts.has_value() || !status_str.has_value() || !points.has_value()) {
    return;
  }
  msg::RouteStatus status{};
  if (!msg::from_string(*status_str, status)) {
    return;
  }
  std::optional<Cell> target_cell;
  if (!parse_optional_cell(msg, "target_cell", target_cell)) {
    return;
  }

  CachedRoute entry;
  entry.ball_seq = *ball_seq;
  entry.timestamp_s = *ts;
  entry.msg.ball_seq = *ball_seq;
  entry.msg.status = status;
  entry.msg.target_cell = target_cell;
  entry.msg.target_points_mm = *points;
  if (const auto maze_id = get_string(msg, "maze_id")) {
    entry.msg.maze_id = *maze_id;
  }

  latest_route_ = entry;
  cache_route(routes_by_ball_seq_, entry);
  try_publish_for_seq(entry.ball_seq, clock_());
}

void AutoControllerApp::on_ai_variables(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto request_id = get_string(msg, "request_id");
  const ondos::VariableChanges changes = ondos::check_variable_changes(kAiKey, msg);
  if (changes.is_rejected()) {
    publish_reply(request_id, msg::ReplyResult::kRejected, changes.rejection);
    return;
  }

  std::optional<std::string> requested_model;
  bool numeric_changed = false;
  for (const auto& [name, value] : changes.values.items()) {
    if (name == "model_version") {
      if (value.is_string()) {
        requested_model = value.get<std::string>();
      }
      continue;
    }
    ai_values_[name] = value;
    numeric_changed = true;
  }

  bool model_changed = false;
  if (requested_model.has_value()) {
    if (is_between_games()) {
      pending_model_version_.reset();
      std::string load_error;
      if (!apply_model_version(*requested_model, &load_error)) {
        if (numeric_changed) {
          save_persisted_config();
          publish_ai_variables_spec();
        }
        publish_reply(request_id, msg::ReplyResult::kFailed, load_error);
        return;
      }
      model_changed = true;
    } else {
      if (*requested_model != kNoModelChoice) {
        const auto versions = list_model_versions(options_.models_dir);
        if (std::find(versions.begin(), versions.end(), *requested_model) == versions.end()) {
          if (numeric_changed) {
            save_persisted_config();
            publish_ai_variables_spec();
          }
          publish_reply(request_id, msg::ReplyResult::kFailed,
                        "model_version not found: " + *requested_model);
          return;
        }
      }
      pending_model_version_ = *requested_model;
      model_changed = true;
    }
  }

  if (numeric_changed || model_changed) {
    save_persisted_config();
    publish_ai_variables_spec();
  }
  const auto limited_reason = join_limited(changes.limited);
  publish_reply(request_id, msg::ReplyResult::kDone, limited_reason);
}

void AutoControllerApp::on_pid_variables(const Json& msg) {
  if (!msg.is_object() || is_replay(msg)) {
    return;
  }
  const auto request_id = get_string(msg, "request_id");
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
  const auto limited_reason = join_limited(changes.limited);
  publish_reply(request_id, msg::ReplyResult::kDone, limited_reason);
}

msg::AiStatusMessage AutoControllerApp::tick(std::optional<double> at_s) {
  const double now = at_s.has_value() ? *at_s : clock_();
  const StatusDecision decision = evaluate_tick_status(now);
  if (decision.status != msg::AiStatus::kActive) {
    reset_controllers();
  }
  return publish_status(decision.status, decision.active_controller, decision.route_points);
}

void AutoControllerApp::cache_ball(std::deque<CachedBall>& queue, const CachedBall& entry) {
  const auto it = std::find_if(queue.begin(), queue.end(),
                               [&](const CachedBall& item) { return item.seq == entry.seq; });
  if (it != queue.end()) {
    queue.erase(it);
  }
  queue.push_back(entry);
  while (queue.size() > kMaxCachedSamples) {
    queue.pop_front();
  }
}

void AutoControllerApp::cache_route(std::deque<CachedRoute>& queue, const CachedRoute& entry) {
  const auto it = std::find_if(queue.begin(), queue.end(),
                               [&](const CachedRoute& item) { return item.ball_seq == entry.ball_seq; });
  if (it != queue.end()) {
    queue.erase(it);
  }
  queue.push_back(entry);
  while (queue.size() > kMaxCachedSamples) {
    queue.pop_front();
  }
}

const AutoControllerApp::CachedBall* AutoControllerApp::find_ball(const std::deque<CachedBall>& queue,
                                                                  std::int64_t seq) {
  const auto it = std::find_if(queue.rbegin(), queue.rend(),
                               [seq](const CachedBall& item) { return item.seq == seq; });
  return it != queue.rend() ? &(*it) : nullptr;
}

const AutoControllerApp::CachedRoute* AutoControllerApp::find_route(
    const std::deque<CachedRoute>& queue, std::int64_t ball_seq) {
  const auto it = std::find_if(queue.rbegin(), queue.rend(),
                               [ball_seq](const CachedRoute& item) { return item.ball_seq == ball_seq; });
  return it != queue.rend() ? &(*it) : nullptr;
}

bool AutoControllerApp::is_between_games() const {
  return !game_state_.has_value() || game_state_->state == msg::State::kSetup ||
         game_state_->state == msg::State::kReady;
}

void AutoControllerApp::reset_controllers() {
  pid_.reset();
  ai_shaper_.reset();
  pid_shaper_.reset();
  previous_action_ = {};
  previous_ball_ts_.reset();
}

void AutoControllerApp::load_persisted_config() {
  if (!options_.config_path.has_value()) {
    return;
  }
  std::ifstream input(*options_.config_path);
  if (!input.is_open()) {
    return;
  }
  const Json doc = Json::parse(input, nullptr, /*allow_exceptions=*/false);
  if (!doc.is_object()) {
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
    AIController candidate = ai_controller_.has_value() ? *ai_controller_ : AIController(options_.models_dir);
    candidate.load(version);
    ai_controller_ = std::move(candidate);
    if (const auto loaded_version = ai_controller_->model_version(); loaded_version.has_value()) {
      ai_values_["model_version"] = *loaded_version;
    }
    return true;
  } catch (const ModelLoadError& exc) {
    if (error_out != nullptr) {
      *error_out = exc.what();
    }
    return false;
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
  const std::string current = get_string(ai_values_, "model_version").value_or(std::string(kNoModelChoice));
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

void AutoControllerApp::publish_reply(std::optional<std::string_view> request_id,
                                      msg::ReplyResult result,
                                      std::optional<std::string_view> reason) {
  if (!publish_ || !request_id.has_value()) {
    return;
  }
  msg::SysReply reply;
  reply.request_id = std::string(*request_id);
  reply.result = result;
  if (reason.has_value()) {
    reply.reason = std::string(*reason);
  }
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
    double at_s, const CachedBall* ball) const {
  const double max_age_ms = static_cast<double>(constants::kControllerInputMaxAgeMs);
  if ((vision_online_.has_value() && !*vision_online_) || ball == nullptr ||
      !is_timestamp_fresh(ball->timestamp_s, at_s, max_age_ms) || !ball->msg.is_visible) {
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
    double at_s, msg::ActiveController active_ctrl, const CachedBall& ball,
    const CachedRoute* route) const {
  const double max_age_ms = static_cast<double>(constants::kControllerInputMaxAgeMs);
  const auto& active_maze_id = game_state_->maze_id;
  if (route == nullptr || !is_timestamp_fresh(route->timestamp_s, at_s, max_age_ms) ||
      !active_maze_id.has_value() || route->msg.maze_id != *active_maze_id ||
      route->msg.target_cell != maze_->target_cell || route->msg.ball_seq != ball.seq ||
      route->msg.status != msg::RouteStatus::kValid || route->msg.target_points_mm.empty()) {
    return msg::AiStatus::kNoPath;
  }
  if (active_ctrl == msg::ActiveController::kAi &&
      (!ai_controller_.has_value() || !ai_controller_->is_loaded())) {
    return msg::AiStatus::kNoModel;
  }
  return std::nullopt;
}

void AutoControllerApp::resolve_tick_route_pair(const CachedBall& latest_ball, CachedBall& out_ball,
                                                std::optional<CachedRoute>& out_route) const {
  if (const CachedRoute* matched = find_route(routes_by_ball_seq_, latest_ball.seq)) {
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
    double at_s, const CachedBall& ball, const CachedRoute& route) const {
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
  decision.route_points = route.msg.target_points_mm;
  return decision;
}

AutoControllerApp::StatusDecision AutoControllerApp::evaluate_tick_status(double at_s) const {
  StatusDecision decision;
  if (const auto err = check_game_and_platform(at_s, decision.active_controller)) {
    decision.status = *err;
    return decision;
  }
  const CachedBall* latest_ptr = latest_ball_.has_value() ? &(*latest_ball_) : nullptr;
  if (const auto err = check_vision_and_maps(at_s, latest_ptr)) {
    decision.status = *err;
    return decision;
  }

  CachedBall pair_ball;
  std::optional<CachedRoute> pair_route;
  resolve_tick_route_pair(*latest_ball_, pair_ball, pair_route);
  const CachedRoute* route_ptr = pair_route.has_value() ? &(*pair_route) : nullptr;
  if (const auto err = check_route_and_model(at_s, decision.active_controller, pair_ball, route_ptr)) {
    decision.status = *err;
    return decision;
  }
  if (controller_fault_) {
    decision.status = msg::AiStatus::kFault;
    return decision;
  }
  decision.status = msg::AiStatus::kActive;
  decision.route_points = pair_route->msg.target_points_mm;
  return decision;
}

void AutoControllerApp::try_publish_for_seq(std::int64_t ball_seq, double at_s) {
  if (last_answered_ball_seq_.has_value() && *last_answered_ball_seq_ == ball_seq) {
    return;
  }
  const CachedBall* ball = find_ball(balls_by_seq_, ball_seq);
  const CachedRoute* route = find_route(routes_by_ball_seq_, ball_seq);
  if (ball == nullptr || route == nullptr) {
    return;
  }
  // Copy before reset/erase can invalidate queue pointers.
  const CachedBall matched_ball = *ball;
  const CachedRoute matched_route = *route;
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

void AutoControllerApp::run_and_publish_cycle(std::int64_t ball_seq, const CachedBall& ball,
                                              const CachedRoute& route,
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

void AutoControllerApp::publish_ai_command(const CachedBall& ball, const CachedRoute& route,
                                           const msg::PlatformState& platform,
                                           const std::string& maze_id, double max_tilt_deg) {
  const Observation obs = ai_controller_->observation_builder().build(
      ball.msg, platform, previous_action_, route.msg.target_points_mm);
  const NormalizedAction raw_action = ai_controller_->act(obs);
  const double tilt_scale_pct = ai_values_.at("tilt_scale_pct").get<double>();
  const double action_smoothing_pct = ai_values_.at("action_smoothing_pct").get<double>();

  const TargetTiltDeg scaled = to_target_tilt_deg(raw_action, max_tilt_deg, tilt_scale_pct);
  const TargetTiltDeg shaped = ai_shaper_.shape(
      scaled, OutputLimits{max_tilt_deg, action_smoothing_pct});
  if (!std::isfinite(shaped.target_tilt_x_deg) || !std::isfinite(shaped.target_tilt_y_deg)) {
    throw std::invalid_argument("non-finite shaped AI tilt");
  }
  previous_action_ = shaped;

  if (publish_) {
    msg::AiTargetTilt cmd;
    cmd.target_tilt_x_deg = shaped.target_tilt_x_deg;
    cmd.target_tilt_y_deg = shaped.target_tilt_y_deg;
    cmd.model_version = ai_controller_->model_version().value_or("");
    cmd.ball_seq = ball.seq;
    cmd.maze_id = maze_id;
    publish_(topics::kAiTargetTilt, ondos::message_fields(cmd));
  }
}

void AutoControllerApp::publish_pid_command(const CachedBall& ball, const CachedRoute& route,
                                            const std::string& maze_id, double max_tilt_deg) {
  const std::optional<double> dt_s =
      previous_ball_ts_.has_value() ? std::optional<double>(ball.timestamp_s - *previous_ball_ts_)
                                    : std::nullopt;
  pid_.set_max_tilt_deg(max_tilt_deg);
  const TargetTiltDeg raw_tilt = pid_.compute(ball.msg, route.msg.target_points_mm.front(), dt_s);
  const TargetTiltDeg shaped = pid_shaper_.shape(raw_tilt, OutputLimits{max_tilt_deg, std::nullopt});
  if (!std::isfinite(shaped.target_tilt_x_deg) || !std::isfinite(shaped.target_tilt_y_deg)) {
    throw std::invalid_argument("non-finite shaped PID tilt");
  }
  previous_ball_ts_ = ball.timestamp_s;

  if (publish_) {
    msg::ControlTargetTilt cmd;
    cmd.target_tilt_x_deg = shaped.target_tilt_x_deg;
    cmd.target_tilt_y_deg = shaped.target_tilt_y_deg;
    cmd.ball_seq = ball.seq;
    cmd.maze_id = maze_id;
    publish_(topics::kControlTargetTilt, ondos::message_fields(cmd));
  }
}

}  // namespace ondos::auto_controller
