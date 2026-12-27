// Fake Bus: an in-process broker shared by every Bus of the process (see fakes.h).
//
// The broker only stores retained messages and hands every message to every connected Bus through that Bus's
// EventLoop; each Bus picks the messages of its own subscriptions in its loop thread, so subscriptions need no lock.
#include <algorithm>
#include <atomic>
#include <iostream>
#include <map>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "bus_rules.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"

namespace ondos {
namespace {

using detail::topic_matches;

struct Packet {
  std::string topic;
  Json message;                   // JSON message, or the bool of sys/online/<program>; null when cleared
  std::vector<std::uint8_t> jpeg;  // vision/image
  bool is_retained = false;        // true only on deliveries caused by a subscription, as in MQTT
  std::uint64_t number = 0;        // order of arrival at the broker

  [[nodiscard]] bool is_cleared() const { return message.is_null() && jpeg.empty(); }
};

void log_warning(const std::string& program, const std::string& text) {
  std::clog << "ondos bus (" << program << ", fake): " << text << '\n';
}

struct Subscription {
  std::string pattern;
  Bus::Callback callback;
  ReplayMessages replay = ReplayMessages::Ignore;
  std::uint64_t since = 0;  // broker packet number at subscribe time: older live messages are not for it
};

// One Bus as the broker sees it. Shared with the delivery tasks, so a Bus may go away while tasks are queued.
struct Client {
  Client(EventLoop& loop_, std::string program_, BusOptions options_)
      : loop(loop_), program(std::move(program_)), options(std::move(options_)) {}

  EventLoop& loop;
  const std::string program;
  const BusOptions options;
  std::atomic<bool> wants_connection{false};
  std::atomic<bool> is_connected{false};
  std::atomic<std::uint64_t> rejected_count{0};
  std::atomic<std::uint64_t> dropped_count{0};

  // Loop thread only.
  std::map<std::uint64_t, Subscription> subscriptions;
  std::uint64_t next_subscription = 1;
  std::map<std::string, std::uint64_t> seq_by_topic;
  std::map<std::string, ReceivedMessage> latest;
  // One repeat filter per pattern, as the real Bus keeps one per subscription identifier (#357): a message seen by
  // one pattern is still new for a pattern subscribed later.
  std::map<std::string, detail::RepeatFilter> repeats_by_pattern;
  std::map<std::string, Packet> held_retained;  // newest retained message per topic while disconnected (bus.h)


  void receive(const Packet& packet, std::optional<std::uint64_t> only_subscription);
  bool passes_checks(const TopicInfo& info, ReceivedMessage& received);
  void forget_pattern_if_unused(const std::string& pattern);  // after a subscription went
};

class Broker {
 public:
  static Broker& instance() {
    static Broker broker;
    return broker;
  }

  void add(const std::shared_ptr<Client>& client) {
    const std::lock_guard<std::mutex> lock(mutex_);
    clients_.push_back(client);
  }

  // Stores a retained message and hands the message to every connected client; live deliveries carry no
  // retain flag.
  void route(Packet packet) {
    std::vector<std::shared_ptr<Client>> receivers;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      packet.number = ++packet_count_;
      log_.push_back({packet.topic, packet.message, packet.is_retained});
      if (packet.is_retained) {
        if (packet.is_cleared()) {
          retained_.erase(packet.topic);
        } else {
          retained_[packet.topic] = packet;
        }
      }
      packet.is_retained = false;
      receivers = connected_clients_locked();
    }
    for (const auto& client : receivers) {
      std::weak_ptr<Client> weak = client;
      client->loop.post([weak, packet] {
        if (auto c = weak.lock()) {
          c->receive(packet, std::nullopt);
        }
      });
    }
  }

  // The retained messages of a new subscription, delivered to it alone.
  void send_retained(const std::shared_ptr<Client>& client, std::uint64_t subscription, const std::string& pattern) {
    std::vector<Packet> packets;
    {
      const std::lock_guard<std::mutex> lock(mutex_);
      for (const auto& [topic, packet] : retained_) {
        if (topic_matches(pattern, topic)) {
          packets.push_back(packet);
        }
      }
    }
    std::weak_ptr<Client> weak = client;
    for (auto& packet : packets) {
      client->loop.post([weak, packet = std::move(packet), subscription] {
        if (auto c = weak.lock()) {
          c->receive(packet, subscription);
        }
      });
    }
  }

  [[nodiscard]] std::uint64_t packet_count() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return packet_count_;
  }

  [[nodiscard]] bool is_up() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return is_up_;
  }

  void set_up(bool is_up);

  void reset() {
    const std::lock_guard<std::mutex> lock(mutex_);
    retained_.clear();
    log_.clear();
    is_up_ = true;
  }

  std::vector<fakes::PublishedMessage> published() const {
    const std::lock_guard<std::mutex> lock(mutex_);
    return log_;
  }

  std::optional<Json> retained(std::string_view topic) const {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = retained_.find(std::string(topic));
    return it == retained_.end() ? std::nullopt : std::optional<Json>(it->second.message);
  }

 private:
  std::vector<std::shared_ptr<Client>> connected_clients_locked() {
    std::vector<std::shared_ptr<Client>> connected;
    std::vector<std::weak_ptr<Client>> alive;
    for (const auto& weak : clients_) {
      if (auto client = weak.lock()) {
        alive.push_back(weak);
        if (client->is_connected) {
          connected.push_back(client);
        }
      }
    }
    clients_.swap(alive);
    return connected;
  }

  mutable std::mutex mutex_;
  bool is_up_ = true;
  std::uint64_t packet_count_ = 0;
  std::vector<std::weak_ptr<Client>> clients_;
  std::map<std::string, Packet> retained_;
  std::vector<fakes::PublishedMessage> log_;
};

// Called from the loop thread, or from a test while the loop is not running: it reads the subscriptions.
void go_online(const std::shared_ptr<Client>& client) {
  client->is_connected = true;
  if (client->options.announce_online) {
    Broker::instance().route({topics::sys_online(client->program), true, {}, true});
  }
  for (const auto& [topic, packet] : client->held_retained) {  // right after sys/online = true (bus.h)
    Broker::instance().route(packet);
  }
  client->held_retained.clear();
  // Every pattern is subscribed again, so retained messages come again.
  for (const auto& [id, subscription] : client->subscriptions) {
    Broker::instance().send_retained(client, id, subscription.pattern);
  }
}

void Broker::set_up(bool is_up) {
  std::vector<std::shared_ptr<Client>> reconnecting;
  {
    const std::lock_guard<std::mutex> lock(mutex_);
    is_up_ = is_up;
    for (const auto& weak : clients_) {
      if (auto client = weak.lock()) {
        if (!is_up) {
          client->is_connected = false;
        } else if (client->wants_connection && !client->is_connected) {
          reconnecting.push_back(client);
        }
      }
    }
  }
  for (const auto& client : reconnecting) {
    go_online(client);
  }
}

}  // namespace

bool Client::passes_checks(const TopicInfo& info, ReceivedMessage& received) {
  CheckLog log;
  // Repeats are checked per pattern in receive().
  const auto verdict = detail::check_received(info, received, options.check_messages, nullptr, log);
  if (verdict == detail::ReceiveVerdict::Reject) {
    ++rejected_count;
    log_warning(program, "message on " + received.topic + " dropped: " + log.rejection);
  }
  for (const auto& warning : log.warnings) {
    log_warning(program, received.topic + ": " + warning);
  }
  return verdict == detail::ReceiveVerdict::Accept;
}

void Client::receive(const Packet& packet, std::optional<std::uint64_t> only_subscription) {
  if (packet.is_cleared() || !is_connected) {
    return;
  }
  const TopicInfo* info = find_topic(packet.topic);
  if (info == nullptr) {
    ++rejected_count;
    log_warning(program, "message on unknown topic " + packet.topic + " dropped");
    return;
  }
  ReceivedMessage received{packet.topic, packet.message, packet.jpeg, now_s(), packet.is_retained};
  if (!passes_checks(*info, received)) {
    return;
  }
  const bool is_replay = detail::is_replay(received.message);
  // Repeated QoS 1 deliveries are dropped per pattern; retained deliveries are never repeats. Each pattern is
  // checked once per message, so two callbacks on one pattern both get it.
  const bool can_repeat = info->payload == Payload::Json && !received.is_retained;
  std::map<std::string, bool> is_repeat_by_pattern;
  std::vector<std::uint64_t> targets;
  for (const auto& [id, subscription] : subscriptions) {
    const bool is_wanted = !only_subscription || *only_subscription == id;
    const bool is_new_enough = only_subscription || packet.number > subscription.since;
    if (!is_wanted || !is_new_enough || !topic_matches(subscription.pattern, packet.topic) ||
        (is_replay && subscription.replay == ReplayMessages::Ignore)) {
      continue;
    }
    if (can_repeat) {
      const auto [checked, is_new] = is_repeat_by_pattern.try_emplace(subscription.pattern, false);
      if (is_new) {
        checked->second =
            repeats_by_pattern[subscription.pattern].is_repeat(received.topic, received.message);
      }
      if (checked->second) {
        continue;
      }
    }
    targets.push_back(id);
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

struct Bus::Impl {
  std::shared_ptr<Client> client;

  void send(Packet packet) const {
    if (!client->is_connected) {
      if (packet.is_retained) {
        client->held_retained[packet.topic] = std::move(packet);  // sent on the reconnect; a newer one replaces it
        return;
      }
      ++client->dropped_count;
      log_warning(client->program, "broker disconnected, " + packet.topic + " dropped");
      return;
    }
    Broker::instance().route(packet);
  }
};

Bus::Bus(EventLoop& loop, std::string program, BusOptions options)
    : impl_(std::make_unique<Impl>()) {
  if (!is_program_id(program)) {
    throw std::invalid_argument("unknown program id " + program);
  }
  impl_->client = std::make_shared<Client>(loop, std::move(program), std::move(options));
  Broker::instance().add(impl_->client);
}

Bus::~Bus() { close(); }

void Bus::connect() {
  impl_->client->wants_connection = true;
  if (Broker::instance().is_up() && !impl_->client->is_connected) {
    go_online(impl_->client);
  }
}

bool Bus::is_connected() const { return impl_->client->is_connected; }

void Bus::close() {
  auto& client = *impl_->client;
  if (client.is_connected && client.options.announce_online) {
    Broker::instance().route({topics::sys_online(client.program), false, {}, true});
  }
  client.wants_connection = false;
  client.is_connected = false;
}

SubscriptionId Bus::subscribe(std::string pattern, Callback callback, ReplayMessages replay) {
  auto& client = impl_->client;
  const std::uint64_t id = client->next_subscription++;
  client->subscriptions[id] = {pattern, std::move(callback), replay, Broker::instance().packet_count()};
  if (client->is_connected) {
    Broker::instance().send_retained(client, id, pattern);
  }
  return SubscriptionId{id};
}

void Client::forget_pattern_if_unused(const std::string& pattern) {
  const bool is_used = std::any_of(subscriptions.begin(), subscriptions.end(),
                                   [&](const auto& entry) { return entry.second.pattern == pattern; });
  if (!is_used) {
    repeats_by_pattern.erase(pattern);  // as the real Bus drops the repeat lists of a forgotten identifier
  }
}

bool Bus::unsubscribe(SubscriptionId subscription) {
  Client& client = *impl_->client;
  const auto it = client.subscriptions.find(static_cast<std::uint64_t>(subscription));
  if (it == client.subscriptions.end()) {
    return false;
  }
  const std::string pattern = it->second.pattern;
  client.subscriptions.erase(it);
  client.forget_pattern_if_unused(pattern);
  return true;
}

std::size_t Bus::unsubscribe(const std::string& pattern) {
  auto& subscriptions = impl_->client->subscriptions;
  std::size_t removed = 0;
  for (auto it = subscriptions.begin(); it != subscriptions.end();) {
    if (it->second.pattern == pattern) {
      it = subscriptions.erase(it);
      ++removed;
    } else {
      ++it;
    }
  }
  impl_->client->forget_pattern_if_unused(pattern);
  return removed;
}

void Bus::resubscribe() {
  auto& client = impl_->client;
  if (client->is_connected) {
    for (const auto& [id, subscription] : client->subscriptions) {
      Broker::instance().send_retained(client, id, subscription.pattern);
    }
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
  impl_->send({std::string(topic), message, {}, info.retained});
  return message;
}

void Bus::publish_raw(std::string_view topic, const Json& message, std::optional<bool> retain) {
  const TopicInfo& info = detail::publish_raw_info(topic);
  if (impl_->client->options.check_messages) {
    detail::check_before_send(info, message);
  }
  impl_->send({std::string(topic), message, {}, retain.value_or(info.retained)});
}

void Bus::publish_jpeg(std::string_view topic, std::vector<std::uint8_t> jpeg) {
  const TopicInfo& info = detail::publish_info(topic, Payload::Jpeg);
  impl_->send({std::string(topic), nullptr, std::move(jpeg), info.retained});
}

void Bus::clear_retained(std::string_view topic) { impl_->send({std::string(topic), nullptr, {}, true}); }

std::optional<ReceivedMessage> Bus::latest(std::string_view topic) const {
  const auto& latest = impl_->client->latest;
  const auto it = latest.find(std::string(topic));
  return it == latest.end() ? std::nullopt : std::optional<ReceivedMessage>(it->second);
}

std::uint64_t Bus::rejected_count() const { return impl_->client->rejected_count; }

std::uint64_t Bus::dropped_while_disconnected_count() const { return impl_->client->dropped_count; }

void Bus::count_unreadable(const std::string& topic, const std::string& reason) {
  ++impl_->client->rejected_count;
  log_warning(impl_->client->program, "message on " + topic + " not readable: " + reason);
}

namespace fakes {

void reset() {
  Broker::instance().reset();
  set_now_s(kStartTimeS);
}

void set_broker_up(bool is_up) { Broker::instance().set_up(is_up); }

void crash(Bus& bus) {
  // The test reaches the client through the public interface: the Last Will is sys/online/<program> = false.
  bus.close();
}

std::vector<PublishedMessage> published() { return Broker::instance().published(); }

std::optional<Json> retained(std::string_view topic) { return Broker::instance().retained(topic); }

}  // namespace fakes
}  // namespace ondos
