// What the real Bus (src/runtime/bus.cpp) and the fake Bus (fakes/src/fake_bus.cpp) share, so both follow bus.h and
// bus.py the same way: topic matching, the envelope, the checks on send and on receive, the repeat filter.
// Internal to shared/cpp; modules use bus.h.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

#include "ondos/bus.h"
#include "ondos/json.h"
#include "ondos/message.h"
#include "ondos/topic_info.h"

namespace ondos::detail {

constexpr std::size_t kRepeatWindow = 32;  // messages per topic remembered to drop repeats, as bus.py

// MQTT topic filter matching: + is one level, # (last) is the rest, including none.
bool topic_matches(std::string_view pattern, std::string_view topic);

// The info of a topic this program publishes with the given payload; throws std::invalid_argument for an unknown
// topic or another payload.
const TopicInfo& publish_info(std::string_view topic, Payload payload);

// The info of a topic for publish_raw: JSON or bool payload; throws std::invalid_argument otherwise.
const TopicInfo& publish_raw_info(std::string_view topic);

// publish(): the fields with the envelope added. Throws std::invalid_argument for fields that are not a JSON object
// or that hold an envelope field (bus.py raises too).
Json add_envelope(const TopicInfo& info, Json fields, std::uint64_t seq, std::string_view writer);

// A message this program sends must pass the checks, as bus.py validate(): a bool on bool topics
// (sys/online/<program>), the IF-07 checks on JSON topics. Clamping topics are checked on a copy, so the message goes
// out as the caller built it. Throws std::invalid_argument (a bug in the caller).
void check_before_send(const TopicInfo& info, const Json& message);

// Repeated QoS 1 deliveries: the same writer, seq and timestamp_s as one of the last kRepeatWindow on the topic.
class RepeatFilter {
 public:
  // True if the message was seen already; otherwise remembers it.
  bool is_repeat(const std::string& topic, const Json& message);

 private:
  std::map<std::string, std::deque<std::tuple<std::string, std::uint64_t, double>>> seen_;
};

enum class ReceiveVerdict {
  Accept,
  Ignore,  // not for this program: retained cs/variables (bus fix 3) or a repeated delivery
  Reject,  // fails the checks; counted in rejected_count() and logged with log.rejection
};

// Decides on a message that arrived. JSON checks may clamp (cs/command, cs/variables), so received changes; log gets
// the warnings and the rejection. repeats = nullptr: the caller checks repeated deliveries itself (patterns_of_copy).
ReceiveVerdict check_received(const TopicInfo& info, ReceivedMessage& received, bool check_messages,
                              RepeatFilter* repeats, CheckLog& log);

// MQTT 5 subscription identifiers (#357): the patterns an accepted copy of a message goes to. The broker sends one
// copy per matching subscription, or one copy with several identifiers. An identifier of a pattern that was
// unsubscribed meanwhile is left out, and so is one for which a live JSON message repeats an earlier delivery
// (QoS 1): the repeat filter is per subscription, so the copy for a second subscription is not a repeat.
std::set<std::string> patterns_of_copy(const std::map<std::string, std::uint32_t>& id_by_pattern,
                                       const std::vector<std::uint32_t>& copy_ids, const TopicInfo& info,
                                       const ReceivedMessage& received,
                                       std::map<std::uint32_t, RepeatFilter>& repeats_by_id);

// writer = replay (IF-09): delivered only to subscriptions that accept replay.
bool is_replay(const Json& message);

// Calls a subscription's callback. An exception must not end the program's EventLoop: it is caught and its text
// returned for the log, as bus.py. Empty when the callback returned.
std::optional<std::string> call_callback(const Bus::Callback& callback, const ReceivedMessage& received);

}  // namespace ondos::detail
