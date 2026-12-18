#include "platform_bridge.h"

#include <exception>
#include <string>
#include <utility>

#include "log.h"
#include "ondos/clock.h"
#include "packets.h"
#include "variables_file.h"

namespace ondos::bridge {
namespace {

const std::string kPortUnavailableReason = "the serial port is not available";
const std::string kEStopLaterReason = "the serial port is not available, the e_stop is sent first after reconnecting";
const std::string kSettingsLaterReason = "the serial port is not available, the settings are sent after reconnecting";

// The request_id of a cs/variables message: missing, null or not a text means there is none.
std::string request_id_of(const Json& message) {
  if (!message.contains("request_id") || !message.at("request_id").is_string()) {
    return "";
  }
  return message.at("request_id").get<std::string>();
}

}  // namespace

PlatformBridge::PlatformBridge(EventLoop& loop, Bus& bus, PlatformBridgeConfig config, SerialLinkOpener open_link)
    : loop_(loop),
      config_(std::move(config)),
      mqtt_(bus, make_mqtt_handlers()),
      replies_(loop, [this](const msg::SysReply& reply) { mqtt_.publish_reply(reply); }),
      board_(loop, config_.port_name, std::move(open_link), make_board_handlers()) {
  if (config_.inject_file) {
    injector_.emplace(
        loop_, load_inject_profile(*config_.inject_file), [this] { return gate_.is_playing_in_glove_mode(now_s()); },
        [this](const serial::InjectGloveData& packet) { board_.send(packet); });
  }
}

PlatformBridge::~PlatformBridge() { stop(); }

MqttHandlers PlatformBridge::make_mqtt_handlers() {
  MqttHandlers handlers;
  handlers.on_game_state = [this](const Delivered<msg::GameState>& message) { handle_game_state(message); };
  handlers.on_game_warning = [this](const Delivered<msg::GameWarning>& message) { handle_game_warning(message); };
  handlers.on_ai_target_tilt = [this](const Delivered<msg::AiTargetTilt>& target) {
    forward_target_tilt(msg::Mode::kAi, target.message.target_tilt_x_deg, target.message.target_tilt_y_deg,
                        target.message.maze_id);
  };
  handlers.on_control_target_tilt = [this](const Delivered<msg::ControlTargetTilt>& target) {
    forward_target_tilt(msg::Mode::kSimple, target.message.target_tilt_x_deg, target.message.target_tilt_y_deg,
                        target.message.maze_id);
  };
  handlers.on_command = [this](const Delivered<msg::CsCommand>& command) { handle_command(command.message); };
  handlers.on_platform_variables = [this](const Json& message) { handle_variables(kPlatformKey, message); };
  handlers.on_glove_variables = [this](const Json& message) { handle_variables(kGloveKey, message); };
  return handlers;
}

BoardLinkHandlers PlatformBridge::make_board_handlers() {
  BoardLinkHandlers handlers;
  handlers.on_payload = [this](const Bytes& payload) { handle_serial_payload(payload); };
  handlers.on_reconnected = [this] { send_settings(); };
  return handlers;
}

void PlatformBridge::start() {
  board_.open();
  load_variables_file(config_.variables_file, variables_);
  mqtt_.subscribe_topics();
  send_settings();
  publish_variables_spec(kPlatformKey);
  publish_variables_spec(kGloveKey);
  settings_timer_ = loop_.call_every(kSettingsResendInterval, [this] { send_settings(); });
  if (injector_) {
    injector_->start();
  }
}

void PlatformBridge::stop() {
  cancel_timer(loop_, settings_timer_);
  replies_.cancel_waits();
  if (injector_) {
    injector_->stop();
  }
  if (save_timer_) {
    cancel_timer(loop_, save_timer_);
    save_variables();
  }
  board_.close();
}

// ---- ESP32 -> bus

// One bad packet must never end the loop: Bus::publish throws for a value it refuses (e.g. NaN), and an exception that
// leaves a receive handler would leave EventLoop::run().
void PlatformBridge::handle_serial_payload(const Bytes& payload) {
  try {
    route_serial_payload(payload);
  } catch (const std::exception& error) {
    log_warning(std::string("dropped a serial packet: ") + error.what());
  }
}

void PlatformBridge::route_serial_payload(const Bytes& payload) {
  switch (payload.front()) {
    case serial::MSG_PLATFORM_STATE:
      forward_platform_state(payload);
      return;
    case serial::MSG_GLOVE_DATA_FWD:
      forward_glove_data(payload);
      return;
    case serial::MSG_GLOVE_STATUS_FWD:
      remember_glove_status(payload);
      return;
    default:
      log_warning("serial packet of unknown type " + std::to_string(payload.front()) + " dropped");
      return;
  }
}

void PlatformBridge::forward_platform_state(const Bytes& payload) {
  const auto packet = read_packet<serial::PlatformState>(payload);
  if (!packet) {
    log_warning("PlatformState of the wrong size dropped");
    return;
  }
  const auto state = platform_state_message(*packet);
  if (!state) {
    log_warning("PlatformState with an unknown code dropped");
    return;
  }
  board_.report_e_stop_state(state->is_e_stop);
  // Before the publish: the Bus throws for a value it refuses (a NaN tilt), and the confirmation must not be lost.
  replies_.report_e_stop_state(state->is_e_stop);
  mqtt_.publish_platform_state(*state);
}

void PlatformBridge::forward_glove_data(const Bytes& payload) {
  const auto packet = read_packet<serial::GloveDataFwd>(payload);
  if (!packet) {
    log_warning("GloveDataFwd of the wrong size dropped");
    return;
  }
  // Before the publish: the Bus throws for a value it refuses (a NaN hand tilt), and the confirmation must not be lost.
  replies_.report_glove_calibrated(packet->is_calibrated != 0);
  mqtt_.publish_glove_state(*packet);
}

void PlatformBridge::remember_glove_status(const Bytes& payload) {
  const auto packet = read_packet<serial::GloveStatusFwd>(payload);
  if (!packet) {
    log_warning("GloveStatusFwd of the wrong size dropped");
    return;
  }
  mqtt_.update_glove_status(*packet);
}

// ---- bus -> ESP32

// The last game/state always replaces the remembered one. It is also the laptop heartbeat of the ESP32 (IF-02), so
// HostState goes out only while the game/state is fresh: a retained game/state of an old run must not look live.
void PlatformBridge::handle_game_state(const Delivered<msg::GameState>& game_state) {
  gate_.update(game_state.envelope.timestamp_s, game_state.message);
  if (!gate_.is_fresh(now_s())) {
    return;
  }
  board_.send(host_state_packet(game_state.message.state, game_state.message.mode));
}

void PlatformBridge::forward_target_tilt(msg::Mode topic_mode, double target_tilt_x_deg, double target_tilt_y_deg,
                                         const std::string& maze_id) {
  if (!gate_.allows_target(topic_mode, maze_id, target_tilt_x_deg, target_tilt_y_deg, now_s())) {
    return;
  }
  board_.send(target_tilt_packet(target_tilt_x_deg, target_tilt_y_deg));
}

void PlatformBridge::handle_game_warning(const Delivered<msg::GameWarning>& warning) {
  if (!gate_.allows_warning(now_s())) {
    return;
  }
  board_.send(warning_packet(warning.message.kind, warning.message.intensity_pct));
}

// The only place that handles cs/command. The replies go out only for a command with a request_id (IF-07).
void PlatformBridge::handle_command(const msg::CsCommand& command) {
  const std::string request_id = command.request_id.value_or("");
  switch (command.cmd) {
    case msg::Command::kEStop:
      handle_e_stop(request_id);
      return;
    case msg::Command::kClearEStop:
      handle_clear_e_stop(request_id);
      return;
    case msg::Command::kCalibrateGlove:
      handle_calibrate_glove(request_id);
      return;
    default:
      return;  // the other commands are for GameManager, Vision and the replay tool
  }
}

// The e_stop goes to the board first, the reply after it. Without a port it is kept and sent first after reconnecting,
// so it is accepted anyway.
void PlatformBridge::handle_e_stop(const std::string& request_id) {
  const bool is_sent = board_.send_e_stop();
  replies_.accepted(request_id, msg::Command::kEStop, is_sent ? std::nullopt : std::make_optional(kEStopLaterReason));
  replies_.wait_for_e_stop(request_id, msg::Command::kEStop, true);
}

void PlatformBridge::handle_clear_e_stop(const std::string& request_id) {
  if (!send_or_reject(ondos::SerialCommand::ClearEStop, msg::Command::kClearEStop, request_id)) {
    return;
  }
  replies_.accepted(request_id, msg::Command::kClearEStop);
  replies_.wait_for_e_stop(request_id, msg::Command::kClearEStop, false);
}

void PlatformBridge::handle_calibrate_glove(const std::string& request_id) {
  if (!send_or_reject(ondos::SerialCommand::CalibrateGlove, msg::Command::kCalibrateGlove, request_id)) {
    return;
  }
  replies_.accepted(request_id, msg::Command::kCalibrateGlove);
  replies_.wait_for_glove_calibration(request_id);
}

// Not kept for later: a clear_e_stop or a calibration that arrives late is worse than none.
bool PlatformBridge::send_or_reject(ondos::SerialCommand command, msg::Command cmd, const std::string& request_id) {
  if (board_.send(command_packet(command))) {
    return true;
  }
  log_warning(std::string(to_string(cmd)) + " dropped, the serial port is not available");
  replies_.rejected(request_id, cmd, kPortUnavailableReason);
  return false;
}

// Settings goes out once for all changes of a message, and only if one changed. The spec is published even when nothing
// changed: the Control Station shows a value only from the spec (IF-07), so a dropped value snaps back. The reply is
// the last of the three.
void PlatformBridge::handle_variables(std::string_view key, const Json& message) {
  const VariablesUpdate update = variables_.update(key, message);
  bool is_settings_sent = true;
  if (update.is_changed) {
    is_settings_sent = send_settings();
    schedule_save();
  }
  publish_variables_spec(key);
  reply_to_variables(request_id_of(message), update, is_settings_sent);
}

// done if at least one value was accepted, with what was limited or refused as the reason; rejected if none was.
void PlatformBridge::reply_to_variables(const std::string& request_id, const VariablesUpdate& update,
                                        bool is_settings_sent) {
  std::string text = update.text;
  if (!is_settings_sent) {
    text += (text.empty() ? "" : "; ") + kSettingsLaterReason;
  }
  if (!update.is_accepted) {
    replies_.rejected(request_id, std::nullopt, text);
    return;
  }
  replies_.done(request_id, std::nullopt, text.empty() ? std::nullopt : std::make_optional(text));
}

bool PlatformBridge::send_settings() { return board_.send(variables_.settings()); }

void PlatformBridge::publish_variables_spec(std::string_view key) {
  mqtt_.publish_variables_spec(key, variables_.spec(key));
}

// The first unsaved change starts the delay; the changes that come before it ends go into the same write.
void PlatformBridge::schedule_save() {
  if (save_timer_) {
    return;
  }
  save_timer_ = loop_.call_after(kSaveDelay, [this] {
    save_timer_.reset();
    save_variables();
  });
}

void PlatformBridge::save_variables() { save_variables_file(config_.variables_file, variables_); }

}  // namespace ondos::bridge
