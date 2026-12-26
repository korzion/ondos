// Shared bus helper for every C++ program (IF-03), on libmosquitto and driven by the program's EventLoop.
//
// What it does for you, as the Python helper does:
// - envelope: timestamp_s (laptop clock), seq per topic, version, writer
// - QoS and retained flag from shared/interfaces/topics.json
// - checks on publish (your bug) and on receive (unknown versions and messages that fail the IF-07 checks are
//   dropped and counted)
// - drops repeated QoS 1 deliveries (same writer, seq and timestamp_s as one of the last 32 on the topic)
// - drops writer = replay unless the subscription accepts replay
// - sys/online/<program>: true on connect, false through the MQTT Last Will and on close()
// And for the C++ versions:
// - ignores retained cs/variables/<key> messages (bus fix 3)
// - keeps the latest message of every subscribed topic except vision/image (JPEGs are not copied)
// - callbacks run in the loop thread; nothing blocks the loop; a callback that throws is logged and the bus goes on
// - a message that matches the patterns of two subscriptions (vision/image and vision/#) reaches each callback once,
//   also a JPEG: MQTT 5 with a subscription identifier per pattern, as bus.py and bus.ts (#357)
//
// Clock: t_recv_s and the envelope timestamp_s both come from now_s() (clock.h), the one laptop clock of IF-03, so
// a reader compares them directly (Freshness does).
//
// While the broker is disconnected (agreed in #349):
// - a message on a live topic is dropped, counted in dropped_while_disconnected_count() and logged, instead of
//   being sent late after the reconnect (a ball position seconds late is worse than none);
// - of every retained topic the newest message (also a clear_retained) is kept as it was built and published on the
//   reconnect once the broker has acknowledged sys/online/<program> = true, so the broker never keeps an old value of
//   a topic that is only published on change (vision/maze, game/state, <key>/variables_spec). A newer publish
//   replaces it.
// On the reconnect every pattern is also subscribed again; is_connected() turns true after that.
// A QoS 1 message handed over before the bus noticed the disconnect, and not acknowledged by the broker, is sent again
// after the reconnect, seconds late and not counted as dropped (bus.py and paho do the same; libmosquitto has no way
// to drop it). Rejecting an old cs/command is left to its receivers (follow-up issue of the review of #353).
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/message.h"

namespace ondos {

struct BusOptions {
  std::string host;      // empty = the station broker host of shared/interfaces/constants.json
  int port = 0;          // 0 = the station broker TCP port of shared/interfaces/constants.json
  std::string username;  // user name on the station broker (bus fix 1); empty = the program id; test brokers ignore it
  bool check_messages = true;
  // False: a second connection of a program that has another Bus (or none yet) for its sys/online/<program>. This Bus
  // then never publishes that topic and has no Last Will. The replay tool waits for commands this way, because
  // sys/online/replay is true only while it plays a file (IF-09).
  bool announce_online = true;
};

enum class ReplayMessages { Ignore, Accept };

// One subscription; two subscriptions may share a pattern (two panels on the same topic).
enum class SubscriptionId : std::uint64_t {};

struct ReceivedMessage {
  std::string topic;
  Json message;  // envelope included; a bool for sys/online/<program>; empty for vision/image
  std::vector<std::uint8_t> jpeg;  // vision/image only
  double t_recv_s = 0.0;  // now_s() when the message arrived
  bool is_retained = false;
};

class Bus {
 public:
  using Callback = std::function<void(const ReceivedMessage&)>;

  // program is one of the runtime program ids of IF-03; it becomes the envelope writer.
  Bus(EventLoop& loop, std::string program, BusOptions options = {});
  ~Bus();
  Bus(const Bus&) = delete;
  Bus& operator=(const Bus&) = delete;
  Bus(Bus&&) = delete;
  Bus& operator=(Bus&&) = delete;

  // Starts connecting and returns at once; reconnects by itself. On every connect it publishes
  // sys/online/<program> = true (unless announce_online is off) and subscribes again to every pattern.
  void connect();
  // True once the broker connection is up and every pattern is subscribed again (as bus.py).
  [[nodiscard]] bool is_connected() const;

  // sys/online/<program> = false (waits up to 2 s until it is sent, as bus.py), then disconnect.
  void close();

  // pattern may use the MQTT wildcards + and #. The retained messages of the pattern are delivered to the new
  // subscription only. The broker subscription of a pattern ends when its last subscription is removed.
  SubscriptionId subscribe(std::string pattern, Callback callback, ReplayMessages replay = ReplayMessages::Ignore);

  // Removes only this subscription (a panel that closes); false if it was already removed.
  bool unsubscribe(SubscriptionId subscription);

  // Removes every subscription of the pattern; returns how many were removed.
  std::size_t unsubscribe(const std::string& pattern);

  // Subscribes again so that retained messages are delivered again (Recorder, IF-09).
  void resubscribe();

  // Publishes the topic's own fields with the envelope added (seq counts from 0 per topic); returns the message as
  // built. Never throws for a missing broker; see "While the broker is disconnected" above. Throws
  // std::invalid_argument for an unknown topic, fields that hold an envelope field, or a message that fails the
  // checks (a bug in the caller).
  Json publish(std::string_view topic, Json fields);

  // Publishes a complete message as it is (replay and the fixture publisher): a JSON object, or a bool on
  // sys/online/<program>. Checked as publish when check_messages is on.
  void publish_raw(std::string_view topic, const Json& message, std::optional<bool> retain = std::nullopt);

  void publish_jpeg(std::string_view topic, std::vector<std::uint8_t> jpeg);

  // Removes the retained message of a topic (the launcher, test brokers between tests).
  void clear_retained(std::string_view topic);

  // The latest accepted message of a subscribed topic; always empty for vision/image.
  [[nodiscard]] std::optional<ReceivedMessage> latest(std::string_view topic) const;

  // Messages dropped by the receive checks, and messages a typed subscription could not read. Counted per copy,
  // so with a broker that sends one copy per pattern a bad message counts once per matching pattern.
  [[nodiscard]] std::uint64_t rejected_count() const;

  // Messages on live topics not sent because the broker was disconnected (see above).
  [[nodiscard]] std::uint64_t dropped_while_disconnected_count() const;

  // Typed versions for the structs generated by gen.py (#258). Not for topic families (cs/variables/<key>,
  // <key>/variables_spec): use publish(topics::cs_variables(key), fields) and the untyped subscribe for those.
  template <typename Message>
  Json publish(const Message& message);

  template <typename Message>
  SubscriptionId subscribe(std::function<void(const Delivered<Message>&)> callback,
                           ReplayMessages replay = ReplayMessages::Ignore);

 private:
  // A typed subscription could not read a message (with check_messages off it was never checked): counted in
  // rejected_count() and logged.
  void count_unreadable(const std::string& topic, const std::string& reason);

  struct Impl;
  std::unique_ptr<Impl> impl_;
};

template <typename Message>
Json Bus::publish(const Message& message) {
  static_assert(!MessageTraits<Message>::is_family, "a topic family needs the concrete topic: publish(topic, fields)");
  return publish(MessageTraits<Message>::topic, message_fields(message));
}

template <typename Message>
SubscriptionId Bus::subscribe(std::function<void(const Delivered<Message>&)> callback, ReplayMessages replay) {
  static_assert(!MessageTraits<Message>::is_family, "subscribe to a topic family with the untyped subscribe");
  return subscribe(
      std::string(MessageTraits<Message>::topic),
      [this, callback = std::move(callback)](const ReceivedMessage& received) {
        CheckLog log;
        auto envelope = parse_envelope(received.message, log);
        auto message = parse_message<Message>(received.message, log);
        if (envelope && message) {
          callback(Delivered<Message>{std::move(*envelope), std::move(*message), received.t_recv_s,
                                      received.is_retained});
        } else {
          count_unreadable(received.topic, log.rejection);
        }
      },
      replay);
}

}  // namespace ondos
