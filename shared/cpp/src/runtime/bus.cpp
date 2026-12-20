// The real Bus (#267) on libmosquitto.
//
// libmosquitto's own network thread (mosquitto_loop_start) reads and writes the socket and reconnects by itself.
// Every connect and message callback is posted into the program's EventLoop, so the subscriptions, the latest
// messages and the callbacks are touched only in the loop thread (PORTING.md: one event loop per C++ process, no
// locks). publish() hands the message to libmosquitto, which is thread-safe, and returns at once.
//
// Retained messages go only to subscriptions that have no message of that topic yet: MQTT sends the retained
// messages of a pattern again on every SUBSCRIBE of it, also when a second subscription shares the pattern.
//
// MQTT 5 with a subscription identifier per pattern (#357): the broker sends one copy of a message per matching
// pattern, and a copy reaches only the subscriptions of its own pattern. So a message that matches two patterns
// (vision/image and vision/#) reaches each callback once, also a JPEG, which has no envelope for the repeat filter;
// and the repeat filter is kept per subscription, so the copy for the second pattern is not taken for a repeat.
//
// A connect finishes when the broker acknowledges sys/online = true, not in on_connect: libmosquitto sends the QoS 1
// messages the broker had not acknowledged before the disconnect again only after on_connect returns. Retained
// messages kept while disconnected go after them, so an older one never replaces the newest (review of #353).
#include <mosquitto.h>
#include <mqtt_protocol.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <iostream>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "bus_rules.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"

namespace ondos {
namespace {

constexpr int kKeepaliveS = 10;  // as bus.py
constexpr unsigned kReconnectMinDelayS = 1;
constexpr unsigned kReconnectMaxDelayS = 5;
constexpr int kQosOnline = 1;
constexpr auto kCloseWait = std::chrono::seconds(2);  // for sys/online = false, as bus.py
constexpr std::chrono::milliseconds kFirstConnectRetry{1000};

void log_warning(const std::string& program, const std::string& text) {
  std::clog << "ondos bus (" << program << "): " << text << '\n';
}

void init_library() {
  // Once per process. Never cleaned up: buses may live until the process ends.
  static const int rc = mosquitto_lib_init();
  if (rc != MOSQ_ERR_SUCCESS) {
    throw std::runtime_error(std::string("libmosquitto: ") + mosquitto_strerror(rc));
  }
}

struct Subscription {
  std::string pattern;
  Bus::Callback callback;
  ReplayMessages replay = ReplayMessages::Ignore;
  std::set<std::string> topics_seen;  // topics delivered since the (re)subscribe; their retained message is old
};

// A retained message kept while the broker is disconnected (bus.h).
struct Held {
  std::vector<std::uint8_t> payload;  // empty: clear_retained
  int qos = 1;
};

struct Arrived {
  std::string topic;
  std::vector<std::uint8_t> payload;
  bool is_retained = false;
  double t_recv_s = 0.0;
  std::vector<std::uint32_t> subscription_ids;  // sorted; empty when the copy has none (a broker without MQTT 5)
};

// Shared with libmosquitto's thread and with the tasks queued in the loop. Tasks hold a weak_ptr, so a Bus may go
// away while tasks are queued.
struct Client : std::enable_shared_from_this<Client> {
  Client(EventLoop& loop_, std::string program_, BusOptions options_)
      : loop(loop_), program(std::move(program_)), options(std::move(options_)) {}

  EventLoop& loop;
  const std::string program;
  const BusOptions options;
  mosquitto* mosq = nullptr;

  // Any thread.
  std::atomic<bool> is_session_up{false};  // set by the network thread from on_connect to on_disconnect
  std::atomic<bool> is_link_up{false};    // set by the network thread: messages can be handed to libmosquitto
  std::atomic<bool> is_connected{false};  // set in the loop once every pattern is subscribed again, as bus.py
  std::atomic<std::uint64_t> connection{0};  // +1 on every connect and disconnect
  std::atomic<std::uint64_t> rejected_count{0};
  std::atomic<std::uint64_t> dropped_count{0};
  std::atomic<std::uint64_t> dropped_at_disconnect{0};
  std::atomic<bool> is_drop_logged{false};

  // Newest retained message per topic while disconnected. is_link_up turns true under this lock, after these are
  // sent, so no retained message is left behind.
  std::mutex held_mutex;
  std::map<std::string, Held> held_retained;

  // close() waits until its sys/online = false has been sent.
  std::mutex close_mutex;
  std::condition_variable close_sent;
  int close_mid = 0;
  bool is_close_sent = false;
  bool is_close_unacked = false;  // libmosquitto still holds that false and sends it again on the next connect

  // Network thread only: the sys/online = true of the newest connect; its PUBACK finishes the connect.
  int online_mid = 0;

  // Loop thread only.
  bool is_started = false;         // connect() was called and close() was not
  bool is_thread_running = false;  // libmosquitto's network thread
  bool is_first_connect_logged = false;
  std::optional<EventLoop::TimerId> retry_timer;
  std::map<std::uint64_t, Subscription> subscriptions;
  std::uint64_t next_subscription = 1;
  std::map<std::string, std::uint32_t> broker_id_by_pattern;  // MQTT 5 subscription identifier of each pattern
  std::uint32_t next_broker_id = 1;
  std::map<std::string, std::uint64_t> seq_by_topic;
  std::map<std::string, ReceivedMessage> latest;
  std::map<std::uint32_t, detail::RepeatFilter> repeats_by_id;  // per subscription; 0: a copy with no identifier

  // Hands a message to libmosquitto. While disconnected a retained message is kept for the reconnect, any other
  // is dropped and counted (bus.h).
  void send(const std::string& topic, const void* payload, std::size_t size, int qos, bool retain, int* mid);
  std::uint32_t broker_id(const std::string& pattern);  // the pattern's identifier; a new one for a new pattern
  void forget_pattern(const std::string& pattern);       // after its last subscription went
  void subscribe_pattern(const std::string& pattern);
  void subscribe_all_again();
  void receive(Arrived arrived);
  [[nodiscard]] bool has_pattern(const std::string& pattern) const;
  void try_first_connect();
  void finish_connect();  // network thread

  // libmosquitto callbacks, in its network thread.
  static void on_connect(mosquitto* mosq, void* obj, int rc);
  static void on_disconnect(mosquitto* mosq, void* obj, int rc);
  static void on_publish(mosquitto* mosq, void* obj, int mid);
  static void on_message(mosquitto* mosq, void* obj, const mosquitto_message* message,
                         const mosquitto_property* properties);

 private:
  void send_live(const std::string& topic, const void* payload, std::size_t size, int qos, bool retain, int* mid);
};

void Client::send(const std::string& topic, const void* payload, std::size_t size, int qos, bool retain, int* mid) {
  if (!retain) {
    send_live(topic, payload, size, qos, retain, mid);
    return;
  }
  const std::lock_guard<std::mutex> lock(held_mutex);
  int rc = MOSQ_ERR_NO_CONN;
  if (is_link_up) {
    rc = mosquitto_publish(mosq, mid, topic.c_str(), static_cast<int>(size), payload, qos, true);
  }
  if (rc == MOSQ_ERR_NO_CONN) {
    const auto* bytes = static_cast<const std::uint8_t*>(payload);
    held_retained[topic] = Held{std::vector<std::uint8_t>(bytes, bytes + size), qos};  // a newer one replaces it
  } else if (rc != MOSQ_ERR_SUCCESS) {
    log_warning(program, "publish on " + topic + " failed: " + mosquitto_strerror(rc));
  }
}

void Client::send_live(const std::string& topic, const void* payload, std::size_t size, int qos, bool retain,
                       int* mid) {
  int rc = MOSQ_ERR_NO_CONN;
  if (is_link_up) {
    rc = mosquitto_publish(mosq, mid, topic.c_str(), static_cast<int>(size), payload, qos, retain);
  }
  if (rc == MOSQ_ERR_NO_CONN) {
    ++dropped_count;
    if (!is_drop_logged.exchange(true)) {
      log_warning(program, "broker disconnected: messages are dropped until it is back (first: " + topic + ")");
    }
  } else if (rc != MOSQ_ERR_SUCCESS) {
    log_warning(program, "publish on " + topic + " failed: " + mosquitto_strerror(rc));
  }
}

bool Client::has_pattern(const std::string& pattern) const {
  for (const auto& [id, subscription] : subscriptions) {
    if (subscription.pattern == pattern) {
      return true;
    }
  }
  return false;
}

std::uint32_t Client::broker_id(const std::string& pattern) {
  const auto [it, is_new] = broker_id_by_pattern.try_emplace(pattern, next_broker_id);
  if (is_new) {
    ++next_broker_id;
  }
  return it->second;
}

void Client::forget_pattern(const std::string& pattern) {
  const auto it = broker_id_by_pattern.find(pattern);
  if (it == broker_id_by_pattern.end()) {
    return;
  }
  // The identifier is not used again, so its repeat lists go too.
  repeats_by_id.erase(it->second);
  broker_id_by_pattern.erase(it);  // a copy still on its way for it is dropped in receive()
}

void Client::subscribe_pattern(const std::string& pattern) {
  mosquitto_property* properties = nullptr;
  int rc = mosquitto_property_add_varint(&properties, MQTT_PROP_SUBSCRIPTION_IDENTIFIER, broker_id(pattern));
  if (rc == MOSQ_ERR_SUCCESS) {
    rc = mosquitto_subscribe_v5(mosq, nullptr, pattern.c_str(), 1, 0, properties);
  }
  mosquitto_property_free_all(&properties);
  if (rc != MOSQ_ERR_SUCCESS && rc != MOSQ_ERR_NO_CONN) {  // no connection: the reconnect subscribes again
    log_warning(program, "subscribe to " + pattern + " failed: " + mosquitto_strerror(rc));
  }
}

void Client::subscribe_all_again() {
  std::set<std::string> patterns;
  for (auto& [id, subscription] : subscriptions) {
    subscription.topics_seen.clear();  // every subscription takes the retained messages again
    patterns.insert(subscription.pattern);
  }
  for (const auto& pattern : patterns) {
    subscribe_pattern(pattern);
  }
}

void Client::receive(Arrived arrived) {
  if (arrived.payload.empty()) {
    return;  // a retained message was cleared
  }
  const TopicInfo* info = find_topic(arrived.topic);
  if (info == nullptr) {
    ++rejected_count;
    log_warning(program, "message on unknown topic " + arrived.topic + " dropped");
    return;
  }
  ReceivedMessage received{arrived.topic, nullptr, {}, arrived.t_recv_s, arrived.is_retained};
  if (info->payload == Payload::Jpeg) {
    received.jpeg = std::move(arrived.payload);
  } else {
    received.message = Json::parse(arrived.payload.begin(), arrived.payload.end(), nullptr, false);
    if (received.message.is_discarded()) {
      ++rejected_count;
      log_warning(program, "message on " + arrived.topic + " dropped: not JSON");
      return;
    }
  }
  // Without identifiers (a broker without MQTT 5): every pattern that matches, as with MQTT 3.1.1.
  const bool has_ids = !arrived.subscription_ids.empty();
  CheckLog log;
  const auto verdict = detail::check_received(*info, received, options.check_messages,
                                              has_ids ? nullptr : &repeats_by_id[0], log);
  for (const auto& warning : log.warnings) {
    log_warning(program, received.topic + ": " + warning);
  }
  if (verdict == detail::ReceiveVerdict::Reject) {
    ++rejected_count;
    log_warning(program, "message on " + received.topic + " dropped: " + log.rejection);
  }
  if (verdict != detail::ReceiveVerdict::Accept) {
    return;
  }
  std::set<std::string> copy_patterns;
  if (has_ids) {
    copy_patterns = detail::patterns_of_copy(broker_id_by_pattern, arrived.subscription_ids, *info, received,
                                             repeats_by_id);
    if (copy_patterns.empty()) {
      return;  // a pattern unsubscribed meanwhile, or a repeated delivery
    }
  }

  const bool is_replay = detail::is_replay(received.message);
  std::vector<std::uint64_t> targets;
  for (auto& [id, subscription] : subscriptions) {
    const bool is_for_it = has_ids ? copy_patterns.count(subscription.pattern) > 0
                                   : detail::topic_matches(subscription.pattern, received.topic);
    if (!is_for_it || (is_replay && subscription.replay == ReplayMessages::Ignore)) {
      continue;
    }
    const bool is_new_topic = subscription.topics_seen.insert(received.topic).second;
    if (!received.is_retained || is_new_topic) {
      targets.push_back(id);
    }
  }
  if (targets.empty()) {
    return;
  }
  if (info->payload != Payload::Jpeg) {
    latest[received.topic] = received;
  }
  for (const auto id : targets) {
    const auto it = subscriptions.find(id);  // an earlier callback may have unsubscribed it
    if (it != subscriptions.end()) {
      const Bus::Callback callback = it->second.callback;
      if (const auto failure = detail::call_callback(callback, received)) {
        log_warning(program, *failure);
      }
    }
  }
}

// libmosquitto reconnects by itself only after a connection that was up once; until the first connect succeeds
// (the broker is not running yet) the loop tries again every second.
void Client::try_first_connect() {
  retry_timer.reset();
  const std::string host = options.host.empty() ? std::string(constants::kBrokerHost) : options.host;
  const int port = options.port == 0 ? constants::kBrokerTcpPort : options.port;
  const int rc = mosquitto_connect_async(mosq, host.c_str(), port, kKeepaliveS);
  if (rc != MOSQ_ERR_SUCCESS) {
    if (!is_first_connect_logged) {
      is_first_connect_logged = true;
      log_warning(program, "no broker at " + host + ":" + std::to_string(port) + " yet (" + mosquitto_strerror(rc) +
                               "); retrying");
    }
    std::weak_ptr<Client> weak = weak_from_this();
    retry_timer = loop.call_after(kFirstConnectRetry, [weak] {
      if (auto c = weak.lock()) {
        c->try_first_connect();
      }
    });
    return;
  }
  const int loop_rc = mosquitto_loop_start(mosq);
  if (loop_rc != MOSQ_ERR_SUCCESS) {
    throw std::runtime_error(std::string("libmosquitto network thread: ") + mosquitto_strerror(loop_rc));
  }
  is_thread_running = true;
}

void Client::on_connect(mosquitto* /*mosq*/, void* obj, int rc) {
  auto& client = *static_cast<Client*>(obj);
  if (rc != 0) {
    // With MQTT 5, rc is a CONNACK reason code; mosquitto_connack_string() knows only the MQTT 3 codes.
    log_warning(client.program, std::string("broker refused the connection: ") + mosquitto_reason_string(rc));
    return;
  }
  ++client.connection;
  client.is_session_up = true;
  if (!client.options.announce_online) {
    client.finish_connect();
    return;
  }
  const std::string online = topics::sys_online(client.program);
  const int online_rc =
      mosquitto_publish(client.mosq, &client.online_mid, online.c_str(), 4, "true", kQosOnline, true);
  if (online_rc != MOSQ_ERR_SUCCESS) {
    log_warning(client.program, std::string("publish of sys/online failed: ") + mosquitto_strerror(online_rc));
    client.finish_connect();
  }
}

// After the PUBACK of sys/online = true: the messages libmosquitto sent again went before it (file comment).
void Client::finish_connect() {
  const std::uint64_t this_connection = connection;
  bool is_online_old = false;
  {
    const std::lock_guard<std::mutex> lock(close_mutex);
    is_online_old = std::exchange(is_close_unacked, false);
  }
  if (is_online_old) {  // the false of an earlier close() was sent again after our true (review of #353)
    const std::string online = topics::sys_online(program);
    mosquitto_publish(mosq, nullptr, online.c_str(), 4, "true", kQosOnline, true);
  }
  {
    const std::lock_guard<std::mutex> lock(held_mutex);
    for (const auto& [topic, held] : held_retained) {  // right after sys/online = true is acknowledged (bus.h)
      mosquitto_publish(mosq, nullptr, topic.c_str(), static_cast<int>(held.payload.size()),
                        held.payload.empty() ? nullptr : held.payload.data(), held.qos, true);
    }
    held_retained.clear();
    is_link_up = true;
  }
  const std::uint64_t dropped = dropped_count - dropped_at_disconnect;
  if (is_drop_logged.exchange(false)) {
    log_warning(program, "broker connected again; " + std::to_string(dropped) + " messages were dropped");
  }
  std::weak_ptr<Client> weak = weak_from_this();
  loop.post([weak, this_connection] {
    auto c = weak.lock();
    if (c && c->connection == this_connection) {
      c->subscribe_all_again();
      c->is_connected = true;
    }
  });
}

void Client::on_disconnect(mosquitto* /*mosq*/, void* obj, int rc) {
  auto& client = *static_cast<Client*>(obj);
  client.is_connected = false;
  client.is_session_up = false;
  if (client.is_link_up.exchange(false) && rc != 0) {
    log_warning(client.program, "broker connection lost; reconnecting");
  }
  client.dropped_at_disconnect = client.dropped_count.load();
  ++client.connection;
}

void Client::on_publish(mosquitto* /*mosq*/, void* obj, int mid) {
  auto& client = *static_cast<Client*>(obj);
  if (client.online_mid != 0 && mid == client.online_mid) {
    client.online_mid = 0;
    client.finish_connect();
    return;
  }
  const std::lock_guard<std::mutex> lock(client.close_mutex);
  if (client.close_mid != 0 && mid == client.close_mid) {
    client.is_close_sent = true;
    client.close_sent.notify_all();
  }
}

void Client::on_message(mosquitto* /*mosq*/, void* obj, const mosquitto_message* message,
                        const mosquitto_property* properties) {
  auto& client = *static_cast<Client*>(obj);
  Arrived arrived{message->topic, {}, message->retain, now_s(), {}};
  const auto* bytes = static_cast<const std::uint8_t*>(message->payload);
  arrived.payload.assign(bytes, bytes + message->payloadlen);
  std::uint32_t id = 0;
  for (const mosquitto_property* p =
           mosquitto_property_read_varint(properties, MQTT_PROP_SUBSCRIPTION_IDENTIFIER, &id, false);
       p != nullptr; p = mosquitto_property_read_varint(p, MQTT_PROP_SUBSCRIPTION_IDENTIFIER, &id, true)) {
    arrived.subscription_ids.push_back(id);
  }
  std::sort(arrived.subscription_ids.begin(), arrived.subscription_ids.end());
  std::weak_ptr<Client> weak = client.weak_from_this();
  client.loop.post([weak, arrived = std::move(arrived)]() mutable {
    if (auto c = weak.lock()) {
      c->receive(std::move(arrived));
    }
  });
}

std::string client_id(const std::string& program, const void* address) {
  std::ostringstream id;
  id << "ondos-" << program << '-' << std::hex << reinterpret_cast<std::uintptr_t>(address);
  return id.str();
}

}  // namespace

struct Bus::Impl {
  std::shared_ptr<Client> client;
};

Bus::Bus(EventLoop& loop, std::string program, BusOptions options) : impl_(std::make_unique<Impl>()) {
  if (!is_program_id(program)) {
    throw std::invalid_argument("unknown program id " + program);
  }
  init_library();
  auto client = std::make_shared<Client>(loop, std::move(program), std::move(options));
  client->mosq = mosquitto_new(client_id(client->program, client.get()).c_str(), true, client.get());
  if (client->mosq == nullptr) {
    throw std::runtime_error("libmosquitto: cannot create a client");
  }
  mosquitto_int_option(client->mosq, MOSQ_OPT_TCP_NODELAY, 1);  // small messages at 50 Hz: no Nagle delay
  // MQTT 5 for the subscription identifiers (#357); mosquitto_new(clean_session = true) is a clean start.
  mosquitto_int_option(client->mosq, MOSQ_OPT_PROTOCOL_VERSION, MQTT_PROTOCOL_V5);
  const std::string& user_name = client->options.username.empty() ? client->program : client->options.username;
  mosquitto_username_pw_set(client->mosq, user_name.c_str(), nullptr);  // no password, as bus.py
  if (client->options.announce_online) {
    const std::string online = topics::sys_online(client->program);
    mosquitto_will_set(client->mosq, online.c_str(), 5, "false", kQosOnline, true);
  }
  mosquitto_reconnect_delay_set(client->mosq, kReconnectMinDelayS, kReconnectMaxDelayS, true);
  mosquitto_connect_callback_set(client->mosq, &Client::on_connect);
  mosquitto_disconnect_callback_set(client->mosq, &Client::on_disconnect);
  mosquitto_publish_callback_set(client->mosq, &Client::on_publish);
  mosquitto_message_v5_callback_set(client->mosq, &Client::on_message);
  impl_->client = std::move(client);
}

Bus::~Bus() {
  close();
  mosquitto_destroy(impl_->client->mosq);
}

void Bus::connect() {
  auto& client = *impl_->client;
  if (client.is_started) {
    return;
  }
  client.is_started = true;
  client.try_first_connect();
}

bool Bus::is_connected() const { return impl_->client->is_connected; }

void Bus::close() {
  auto& client = *impl_->client;
  if (!client.is_started) {
    return;
  }
  // Also before the connect has finished: a clean disconnect sends no Last Will.
  if (client.options.announce_online && client.is_session_up) {
    const std::string online = topics::sys_online(client.program);
    std::unique_lock<std::mutex> lock(client.close_mutex);
    client.is_close_sent = false;
    if (mosquitto_publish(client.mosq, &client.close_mid, online.c_str(), 5, "false", kQosOnline, true) ==
        MOSQ_ERR_SUCCESS) {
      client.close_sent.wait_for(lock, kCloseWait, [&client] { return client.is_close_sent; });
    }
    client.is_close_unacked = !client.is_close_sent;
    client.close_mid = 0;
  }
  if (client.retry_timer) {
    client.loop.cancel(*client.retry_timer);
    client.retry_timer.reset();
  }
  mosquitto_disconnect(client.mosq);
  if (client.is_thread_running) {
    mosquitto_loop_stop(client.mosq, false);
    client.is_thread_running = false;
  }
  client.is_first_connect_logged = false;
  client.is_session_up = false;
  client.is_link_up = false;
  client.is_connected = false;
  client.is_started = false;
}

SubscriptionId Bus::subscribe(std::string pattern, Callback callback, ReplayMessages replay) {
  auto& client = *impl_->client;
  const std::uint64_t id = client.next_subscription++;
  client.broker_id(pattern);  // a new pattern gets its identifier now, so a reconnect subscribes it with it
  client.subscriptions[id] = {pattern, std::move(callback), replay, {}};
  if (client.is_connected) {
    client.subscribe_pattern(pattern);  // the broker sends the retained messages again; only this one takes them
  }
  return SubscriptionId{id};
}

bool Bus::unsubscribe(SubscriptionId subscription) {
  auto& client = *impl_->client;
  const auto it = client.subscriptions.find(static_cast<std::uint64_t>(subscription));
  if (it == client.subscriptions.end()) {
    return false;
  }
  const std::string pattern = it->second.pattern;
  client.subscriptions.erase(it);
  if (!client.has_pattern(pattern)) {
    client.forget_pattern(pattern);
    if (client.is_connected) {
      mosquitto_unsubscribe(client.mosq, nullptr, pattern.c_str());
    }
  }
  return true;
}

std::size_t Bus::unsubscribe(const std::string& pattern) {
  auto& client = *impl_->client;
  std::size_t removed = 0;
  for (auto it = client.subscriptions.begin(); it != client.subscriptions.end();) {
    if (it->second.pattern == pattern) {
      it = client.subscriptions.erase(it);
      ++removed;
    } else {
      ++it;
    }
  }
  if (removed > 0) {
    client.forget_pattern(pattern);
    if (client.is_connected) {
      mosquitto_unsubscribe(client.mosq, nullptr, pattern.c_str());
    }
  }
  return removed;
}

void Bus::resubscribe() {
  auto& client = *impl_->client;
  if (client.is_connected) {
    client.subscribe_all_again();
  }
}

Json Bus::publish(std::string_view topic, Json fields) {
  const TopicInfo& info = detail::publish_info(topic, Payload::Json);
  auto& client = *impl_->client;
  Json message =
      detail::add_envelope(info, std::move(fields), client.seq_by_topic[std::string(topic)]++, client.program);
  if (client.options.check_messages) {
    detail::check_before_send(info, message);
  }
  const std::string text = message.dump();
  client.send(std::string(topic), text.data(), text.size(), info.qos, info.retained, nullptr);
  return message;
}

void Bus::publish_raw(std::string_view topic, const Json& message, std::optional<bool> retain) {
  const TopicInfo& info = detail::publish_raw_info(topic);
  auto& client = *impl_->client;
  if (client.options.check_messages) {
    detail::check_before_send(info, message);
  }
  const std::string text = message.dump();
  client.send(std::string(topic), text.data(), text.size(), info.qos, retain.value_or(info.retained), nullptr);
}

void Bus::publish_jpeg(std::string_view topic, std::vector<std::uint8_t> jpeg) {
  const TopicInfo& info = detail::publish_info(topic, Payload::Jpeg);
  impl_->client->send(std::string(topic), jpeg.data(), jpeg.size(), info.qos, info.retained, nullptr);
}

void Bus::clear_retained(std::string_view topic) {
  impl_->client->send(std::string(topic), nullptr, 0, 1, true, nullptr);
}

std::optional<ReceivedMessage> Bus::latest(std::string_view topic) const {
  const auto& latest = impl_->client->latest;
  const auto it = latest.find(std::string(topic));
  return it == latest.end() ? std::nullopt : std::optional<ReceivedMessage>(it->second);
}

void Bus::count_unreadable(const std::string& topic, const std::string& reason) {
  ++impl_->client->rejected_count;
  log_warning(impl_->client->program, "message on " + topic + " not readable: " + reason);
}

std::uint64_t Bus::rejected_count() const { return impl_->client->rejected_count; }

std::uint64_t Bus::dropped_while_disconnected_count() const { return impl_->client->dropped_count; }

}  // namespace ondos
