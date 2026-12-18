// A.5 PlatformBridge: connects the ESP32 serial messages with the MQTT bus, in the one event loop of the program.
#pragma once

#include <chrono>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>

#include "board_link.h"
#include "command_replies.h"
#include "game_state_gate.h"
#include "glove_injector.h"
#include "mqtt_handler.h"
#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "serial_link.h"
#include "timers.h"
#include "variables.h"

namespace ondos::bridge {

// The ESP32 goes back to its default settings when it restarts and does not report the restart, so Settings is sent
// again this often: after a restart, the wrong limits last at most this long.
inline constexpr std::chrono::milliseconds kSettingsResendInterval{1000};
// A moving slider sends up to 10 changes per second; the disk must not hold up the loop for each of them.
inline constexpr std::chrono::milliseconds kSaveDelay{1000};

struct PlatformBridgeConfig {
  std::string port_name;
  std::filesystem::path variables_file;
  std::optional<std::filesystem::path> inject_file;  // test A-T2 only
};

class PlatformBridge {
 public:
  // Throws std::runtime_error if the inject file is not valid; nothing is opened or published then.
  PlatformBridge(EventLoop& loop, Bus& bus, PlatformBridgeConfig config, SerialLinkOpener open_link);
  ~PlatformBridge();
  PlatformBridge(const PlatformBridge&) = delete;
  PlatformBridge& operator=(const PlatformBridge&) = delete;

  // Opens the port (throws std::system_error before anything is published), loads the saved variables, subscribes the
  // topics, sends Settings, publishes both variables_specs and starts the Settings resend.
  void start();

  // Cancels the timers (open command waits get no reply), saves variable changes that are not saved yet and closes
  // the port.
  void stop();

 private:
  MqttHandlers make_mqtt_handlers();
  BoardLinkHandlers make_board_handlers();

  // ---- ESP32 -> bus
  void handle_serial_payload(const Bytes& payload);
  void route_serial_payload(const Bytes& payload);
  void forward_platform_state(const Bytes& payload);
  void forward_glove_data(const Bytes& payload);
  void remember_glove_status(const Bytes& payload);

  // ---- bus -> ESP32
  void handle_game_state(const Delivered<msg::GameState>& game_state);
  void forward_target_tilt(msg::Mode topic_mode, double target_tilt_x_deg, double target_tilt_y_deg,
                           const std::string& maze_id);
  void handle_game_warning(const Delivered<msg::GameWarning>& warning);
  void handle_command(const msg::CsCommand& command);
  void handle_e_stop(const std::string& request_id);
  void handle_clear_e_stop(const std::string& request_id);
  void handle_calibrate_glove(const std::string& request_id);
  bool send_or_reject(ondos::SerialCommand command, msg::Command cmd, const std::string& request_id);
  void handle_variables(std::string_view key, const Json& message);
  void reply_to_variables(const std::string& request_id, const VariablesUpdate& update, bool is_settings_sent);

  bool send_settings();
  void publish_variables_spec(std::string_view key);
  void schedule_save();
  void save_variables();

  EventLoop& loop_;
  const PlatformBridgeConfig config_;
  Variables variables_;
  GameStateGate gate_;
  MqttHandler mqtt_;
  CommandReplies replies_;
  BoardLink board_;
  std::optional<GloveInjector> injector_;
  OptionalTimer settings_timer_;
  OptionalTimer save_timer_;  // set while there are variable changes that are not saved yet
};

}  // namespace ondos::bridge
