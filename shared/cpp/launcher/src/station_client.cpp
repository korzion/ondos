#include "station_client.h"

#include <mosquitto.h>

#include <stdexcept>
#include <thread>

#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/topic_info.h"

namespace ondos::launcher {
namespace {

constexpr char kUserName[] = "launcher";  // shared/bus/station.acl
constexpr int kKeepAliveS = 10;
// The highest QoS of IF-03: the broker delivers each message at the lower of its own QoS and this one.
constexpr int kSubscriptionQos = 1;
constexpr int kMaxPacketsPerLoop = 1;  // libmosquitto: the argument is unused, 1 is the documented value

StationClient& client_of(void* self) { return *static_cast<StationClient*>(self); }

}  // namespace

StationClient::StationClient(int broker_port) : broker_port_(broker_port) {
  mosquitto_lib_init();
  client_ = {mosquitto_new(kUserName, true, this), [](mosquitto* client) {
               mosquitto_destroy(client);
               mosquitto_lib_cleanup();
             }};
  if (!client_) {
    mosquitto_lib_cleanup();
    throw std::runtime_error("libmosquitto: cannot create the launcher's client");
  }
  mosquitto_username_pw_set(client_.get(), kUserName, nullptr);
  mosquitto_connect_callback_set(client_.get(), &StationClient::on_connect);
  mosquitto_disconnect_callback_set(client_.get(), &StationClient::on_disconnect);
  mosquitto_message_callback_set(client_.get(), &StationClient::on_message);
  mosquitto_publish_callback_set(client_.get(), &StationClient::on_publish);
}

StationClient::~StationClient() = default;

bool StationClient::try_connect() {
  const std::string host(constants::kBrokerHost);
  is_socket_open_ = mosquitto_connect(client_.get(), host.c_str(), broker_port_, kKeepAliveS) ==
                    MOSQ_ERR_SUCCESS;
  return is_socket_open_;
}

void StationClient::pump(std::chrono::milliseconds timeout) {
  if (!is_socket_open_) {
    std::this_thread::sleep_for(timeout);
    try_connect();
    return;
  }
  if (mosquitto_loop(client_.get(), static_cast<int>(timeout.count()), kMaxPacketsPerLoop) != MOSQ_ERR_SUCCESS) {
    is_socket_open_ = false;
    is_connected_ = false;
  }
}

bool StationClient::is_connected() const { return is_connected_; }

bool StationClient::is_online(std::string_view program) const {
  const auto online = online_by_topic_.find(topics::sys_online(program));
  return online != online_by_topic_.end() && online->second;
}

void StationClient::forget_online(std::string_view program) {
  online_by_topic_[topics::sys_online(program)] = false;
}

bool StationClient::clear_retained(const std::string& topic) {
  const TopicInfo* info = find_topic(topic);
  if (info == nullptr || !info->retained) {
    throw std::invalid_argument(topic + " is not a retained topic");
  }
  int message_id = 0;
  const int result = mosquitto_publish(client_.get(), &message_id, topic.c_str(), 0, nullptr, info->qos, true);
  if (result == MOSQ_ERR_NO_CONN || result == MOSQ_ERR_CONN_LOST) {
    is_connected_ = false;  // pump() connects again
  }
  if (result != MOSQ_ERR_SUCCESS) {
    return false;
  }
  unacknowledged_clears_.insert(message_id);
  return true;
}

bool StationClient::has_unacknowledged_clears() const { return !unacknowledged_clears_.empty(); }

void StationClient::on_connect(mosquitto* client, void* self, int result) {
  if (result != 0) {
    return;
  }
  client_of(self).is_connected_ = true;
  const std::string online_pattern(topics::kSysOnlineAll);
  mosquitto_subscribe(client, nullptr, online_pattern.c_str(), kSubscriptionQos);
}

void StationClient::on_disconnect(mosquitto* /*client*/, void* self, int /*reason*/) {
  client_of(self).is_connected_ = false;
}

void StationClient::on_message(mosquitto* /*client*/, void* self, const mosquitto_message* message) {
  const std::string payload(static_cast<const char*>(message->payload), static_cast<std::size_t>(message->payloadlen));
  const Json online = Json::parse(payload, nullptr, false);
  client_of(self).online_by_topic_[message->topic] = online.is_boolean() && online.get<bool>();
}

void StationClient::on_publish(mosquitto* /*client*/, void* self, int message_id) {
  client_of(self).unacknowledged_clears_.erase(message_id);
}

}  // namespace ondos::launcher
