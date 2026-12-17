#include "platform_bridge.h"

#include <exception>
#include <string>
#include <utility>

#include "log.h"
#include "ondos/clock.h"
#include "packets.h"
#include "variables_file.h"

namespace ondos::bridge {

PlatformBridge::PlatformBridge(EventLoop& loop, Bus& bus, PlatformBridgeConfig config, SerialLinkOpener open_link)
    : loop_(loop),
      config_(std::move(config)),
      mqtt_(bus, make_mqtt_handlers()),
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
  handlers.on_command = [this](const Delivered<msg::CsCommand>& command) { handle_command(command.message.cmd); };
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
  mqtt_.publish_platform_state(*state);
}

void PlatformBridge::forward_glove_data(const Bytes& payload) {
  const auto packet = read_packet<serial::GloveDataFwd>(payload);
  if (!packet) {
    log_warning("GloveDataFwd of the wrong size dropped");
    return;
  }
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

// The only place that handles cs/command.
void PlatformBridge::handle_command(msg::Command command) {
  switch (command) {
    case msg::Command::kEStop:
      board_.send_e_stop();
      return;
    case msg::Command::kClearEStop:
      send_command(ondos::SerialCommand::ClearEStop, "clear_e_stop");
      return;
    case msg::Command::kCalibrateGlove:
      send_command(ondos::SerialCommand::CalibrateGlove, "calibrate_glove");
      return;
    default:
      return;  // the other commands are for GameManager, Vision and the replay tool
  }
}

// Not kept for later: a clear_e_stop or a calibration that arrives late is worse than none.
void PlatformBridge::send_command(ondos::SerialCommand command, std::string_view name) {
  if (!board_.send(command_packet(command))) {
    log_warning(std::string(name) + " dropped, the serial port is not available");
  }
}

// Settings goes out once for all changes of a message, and only if one changed. The spec is published even when nothing
// changed: the Control Station shows a value only from the spec (IF-07), so a dropped value snaps back.
void PlatformBridge::handle_variables(std::string_view key, const Json& message) {
  if (variables_.update(key, message)) {
    send_settings();
    schedule_save();
  }
  publish_variables_spec(key);
}

void PlatformBridge::send_settings() { board_.send(variables_.settings()); }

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
