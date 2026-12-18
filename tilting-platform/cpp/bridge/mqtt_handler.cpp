#include "mqtt_handler.h"

#include <string>
#include <utility>

#include "ondos/generated/topics.h"
#include "packets.h"
#include "variables.h"

namespace ondos::bridge {

MqttHandler::MqttHandler(Bus& bus, MqttHandlers handlers) : bus_(bus), handlers_(std::move(handlers)) {}

MqttHandler::~MqttHandler() {
  for (const SubscriptionId subscription : subscriptions_) {
    bus_.unsubscribe(subscription);
  }
}

void MqttHandler::subscribe_topics() {
  subscriptions_.push_back(bus_.subscribe<msg::GameState>(handlers_.on_game_state));
  subscriptions_.push_back(bus_.subscribe<msg::GameWarning>(handlers_.on_game_warning));
  subscriptions_.push_back(bus_.subscribe<msg::AiTargetTilt>(handlers_.on_ai_target_tilt));
  subscriptions_.push_back(bus_.subscribe<msg::ControlTargetTilt>(handlers_.on_control_target_tilt));
  subscriptions_.push_back(bus_.subscribe<msg::CsCommand>(handlers_.on_command));
  // The untyped callback gets a ReceivedMessage, the handlers only want its message, so these two need a wrapper.
  subscriptions_.push_back(subscribe_variables(kPlatformKey, handlers_.on_platform_variables));
  subscriptions_.push_back(subscribe_variables(kGloveKey, handlers_.on_glove_variables));
}

SubscriptionId MqttHandler::subscribe_variables(std::string_view key, std::function<void(const Json&)> handler) {
  return bus_.subscribe(topics::cs_variables(key),
                        [handler = std::move(handler)](const ReceivedMessage& received) { handler(received.message); });
}

void MqttHandler::publish_platform_state(const msg::PlatformState& state) { bus_.publish(state); }

void MqttHandler::publish_glove_state(const serial::GloveDataFwd& data) {
  bus_.publish(glove_state_message(data, glove_status_));
}

void MqttHandler::update_glove_status(const serial::GloveStatusFwd& status) { glove_status_ = status; }

void MqttHandler::publish_variables_spec(std::string_view key, const msg::VariablesSpec& spec) {
  bus_.publish(topics::variables_spec(key), message_fields(spec));
}

void MqttHandler::publish_reply(const msg::SysReply& reply) {
  bus_.publish(topics::sys_reply(kProgramName), message_fields(reply));
}

}  // namespace ondos::bridge
