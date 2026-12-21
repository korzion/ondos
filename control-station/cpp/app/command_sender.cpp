#include "app/command_sender.h"

#include <cstdint>
#include <string_view>
#include <utility>

#include "ondos/clock.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr double kMsPerS = 1000.0;

// sys/reply/<program> and sys/online/<program> -> program.
std::string_view program_of(std::string_view topic) { return topic.substr(topic.rfind('/') + 1); }

// IF-07: request_id is 1–64 letters, digits or -. The app's start time in ms keeps ids of two runs apart.
std::string request_id_prefix() {
  const auto start_ms = static_cast<std::uint64_t>(now_s() * kMsPerS);
  return "cs-" + std::to_string(start_ms) + "-";
}

}  // namespace

CommandSender::CommandSender(Bus& bus)
    : bus_(bus),
      request_id_prefix_(request_id_prefix()),
      reply_subscription_(bus.subscribe(
          std::string(topics::kSysReplyAll),
          [this](const ReceivedMessage& received) {
            CheckLog log;
            const auto reply = parse_message<msg::SysReply>(received.message, log);
            if (reply) {
              tracker_.on_reply(program_of(received.topic), *reply);
            }
          },
          ReplayMessages::Accept)),
      online_subscription_(bus.subscribe(std::string(topics::kSysOnlineAll), [this](const ReceivedMessage& received) {
        tracker_.on_online(program_of(received.topic), received.message.is_boolean() && received.message.get<bool>());
      })) {}

CommandSender::~CommandSender() {
  bus_.unsubscribe(reply_subscription_);
  bus_.unsubscribe(online_subscription_);
}

std::optional<std::string> CommandSender::send_command(msg::CsCommand command) {
  if (!bus_.is_connected()) {
    return std::nullopt;
  }
  command.request_id = next_request_id();
  bus_.publish(command);
  tracker_.track(*command.request_id, command.cmd, answering_programs(command.cmd), now_s());
  return command.request_id;
}

std::optional<std::string> CommandSender::send_variable_change(std::string_view key, std::string_view name,
                                                              Json value) {
  if (!bus_.is_connected()) {
    return std::nullopt;
  }
  msg::CsVariables change;
  change.request_id = next_request_id();
  change.values.emplace(std::string(name), std::move(value));
  bus_.publish(topics::cs_variables(key), message_fields(change));
  tracker_.track(*change.request_id, std::nullopt, {config_key_owner(key)}, now_s());
  return change.request_id;
}

void CommandSender::forget(std::string_view request_id) { tracker_.forget(request_id); }

void CommandSender::check_timeouts() { tracker_.check_timeouts(now_s()); }

const ReplyTracker& CommandSender::tracker() const { return tracker_; }

std::string CommandSender::command_status(msg::Command cmd, const std::optional<std::string>& request_id) const {
  const std::string name(msg::to_string(cmd));
  if (!request_id) {
    return name + ": not sent, bus not connected";
  }
  const TrackedRequest* request = tracker_.find(*request_id);
  return request == nullptr ? std::string() : name + ": " + describe(*request);
}

std::string CommandSender::next_request_id() { return request_id_prefix_ + std::to_string(request_count_++); }

}  // namespace ondos::control_station
