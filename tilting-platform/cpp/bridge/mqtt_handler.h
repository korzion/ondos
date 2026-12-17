// The bridge's side of the bus (A.5 MQTTHandler): subscribes the topics it reads and publishes what the ESP32 reports.
#pragma once

#include <functional>
#include <string_view>
#include <vector>

#include "ondos/bus.h"
#include "ondos/generated/messages.h"
#include "ondos_packets.h"

namespace ondos::bridge {

inline constexpr std::string_view kProgramName = "bridge";  // the Bus program id and the sys/reply/<program> topic

// What the bridge does with each topic it reads. The two cs/variables topics give the whole message: the variables
// are checked by name, so the envelope and unknown names are ignored there.
struct MqttHandlers {
  std::function<void(const Delivered<msg::GameState>&)> on_game_state;
  std::function<void(const Delivered<msg::GameWarning>&)> on_game_warning;
  std::function<void(const Delivered<msg::AiTargetTilt>&)> on_ai_target_tilt;
  std::function<void(const Delivered<msg::ControlTargetTilt>&)> on_control_target_tilt;
  std::function<void(const Delivered<msg::CsCommand>&)> on_command;
  std::function<void(const Json& message)> on_platform_variables;
  std::function<void(const Json& message)> on_glove_variables;
};

class MqttHandler {
 public:
  MqttHandler(Bus& bus, MqttHandlers handlers);
  ~MqttHandler();
  MqttHandler(const MqttHandler&) = delete;
  MqttHandler& operator=(const MqttHandler&) = delete;

  // Replay messages are dropped by the Bus (default), and so are retained cs/variables (bus fix 3).
  void subscribe_topics();

  void publish_platform_state(const msg::PlatformState& state);

  // The glove data with the latest glove status, and is_connected = true.
  void publish_glove_state(const serial::GloveDataFwd& data);

  // Remembers battery_pct and firmware_version (1 Hz) for the next glove/state.
  void update_glove_status(const serial::GloveStatusFwd& status);

  // IF-07 spec of the key, retained.
  void publish_variables_spec(std::string_view key, const msg::VariablesSpec& spec);

  // IF-07 reply of the bridge, on sys/reply/bridge.
  void publish_reply(const msg::SysReply& reply);

 private:
  SubscriptionId subscribe_variables(std::string_view key, std::function<void(const Json&)> handler);

  Bus& bus_;
  const MqttHandlers handlers_;  // copied into the subscriptions when they are made
  serial::GloveStatusFwd glove_status_{};
  std::vector<SubscriptionId> subscriptions_;
};

}  // namespace ondos::bridge
