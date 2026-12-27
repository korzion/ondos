#include "bus_rules.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <utility>
#include <vector>

#include "ondos/clock.h"
#include "ondos/generated/messages.h"

namespace ondos::detail {
namespace {

constexpr std::array<const char*, 4> kEnvelopeFields = {"timestamp_s", "seq", "version", "writer"};

std::vector<std::string_view> split_levels(std::string_view text) {
  std::vector<std::string_view> levels;
  std::size_t start = 0;
  while (true) {
    const std::size_t slash = text.find('/', start);
    levels.push_back(text.substr(start, slash == std::string_view::npos ? std::string_view::npos : slash - start));
    if (slash == std::string_view::npos) {
      return levels;
    }
    start = slash + 1;
  }
}

bool starts_with(std::string_view text, std::string_view prefix) { return text.substr(0, prefix.size()) == prefix; }

}  // namespace

bool topic_matches(std::string_view pattern, std::string_view topic) {
  const auto filter = split_levels(pattern);
  const auto levels = split_levels(topic);
  for (std::size_t i = 0; i < filter.size(); ++i) {
    if (filter[i] == "#") {
      return true;
    }
    if (i >= levels.size() || (filter[i] != "+" && filter[i] != levels[i])) {
      return false;
    }
  }
  return filter.size() == levels.size();
}

const TopicInfo& publish_info(std::string_view topic, Payload payload) {
  const TopicInfo* info = find_topic(topic);
  if (info == nullptr || info->payload != payload) {
    throw std::invalid_argument("cannot publish this payload on " + std::string(topic));
  }
  return *info;
}

const TopicInfo& publish_raw_info(std::string_view topic) {
  const TopicInfo* info = find_topic(topic);
  if (info == nullptr || info->payload == Payload::Jpeg) {
    throw std::invalid_argument("cannot publish this payload on " + std::string(topic));
  }
  return *info;
}

Json add_envelope(const TopicInfo& info, Json fields, std::uint64_t seq, std::string_view writer) {
  const std::string topic(info.name);
  if (!fields.is_object()) {
    throw std::invalid_argument("fields of " + topic + " must be a JSON object");
  }
  for (const char* field : kEnvelopeFields) {
    if (fields.contains(field)) {
      throw std::invalid_argument(std::string(field) + " on " + topic + " is filled in by the bus");
    }
  }
  Json message = std::move(fields);
  message["timestamp_s"] = now_s();
  message["seq"] = seq;
  message["version"] = info.version;
  message["writer"] = std::string(writer);
  return message;
}

void check_before_send(const TopicInfo& info, const Json& message) {
  const std::string topic(info.name);
  if (info.payload == Payload::Bool) {
    if (!message.is_boolean()) {
      throw std::invalid_argument("bad message on " + topic + ": the payload must be a bool");
    }
    return;
  }
  CheckLog log;
  Json checked = message;
  if (!check_message(topic, checked, log)) {
    throw std::invalid_argument("bad message on " + topic + ": " + log.rejection);
  }
}

bool RepeatFilter::is_repeat(const std::string& topic, const Json& message) {
  if (!message.is_object()) {
    return false;  // no envelope to compare (a sender without checks); as bus.py
  }
  auto key = std::make_tuple(message.value("writer", std::string()), message.value("seq", std::uint64_t{0}),
                             message.value("timestamp_s", 0.0));
  auto& seen = seen_[topic];
  if (std::find(seen.begin(), seen.end(), key) != seen.end()) {
    return true;
  }
  seen.push_back(std::move(key));
  if (seen.size() > kRepeatWindow) {
    seen.pop_front();
  }
  return false;
}

ReceiveVerdict check_received(const TopicInfo& info, ReceivedMessage& received, bool check_messages,
                              RepeatFilter* repeats, CheckLog& log) {
  if (info.payload == Payload::Jpeg) {
    return ReceiveVerdict::Accept;
  }
  if (info.payload == Payload::Bool) {
    if (check_messages && !received.message.is_boolean()) {
      log.rejection = "the payload must be a bool";
      return ReceiveVerdict::Reject;
    }
    return ReceiveVerdict::Accept;
  }
  if (received.is_retained && starts_with(received.topic, "cs/variables/")) {
    return ReceiveVerdict::Ignore;  // bus fix 3: C++ modules ignore retained cs/variables
  }
  if (check_messages && !check_message(received.topic, received.message, log)) {
    return ReceiveVerdict::Reject;
  }
  // Repeated QoS 1 deliveries are dropped; retained deliveries (a new subscription) always pass.
  if (repeats != nullptr && !received.is_retained && repeats->is_repeat(received.topic, received.message)) {
    return ReceiveVerdict::Ignore;
  }
  return ReceiveVerdict::Accept;
}

std::set<std::string> patterns_of_copy(const std::map<std::string, std::uint32_t>& id_by_pattern,
                                       const std::vector<std::uint32_t>& copy_ids, const TopicInfo& info,
                                       const ReceivedMessage& received,
                                       std::map<std::uint32_t, RepeatFilter>& repeats_by_id) {
  const bool can_repeat = info.payload == Payload::Json && !received.is_retained;
  std::set<std::string> patterns;
  for (const auto& [pattern, id] : id_by_pattern) {
    if (std::find(copy_ids.begin(), copy_ids.end(), id) == copy_ids.end()) {
      continue;
    }
    if (can_repeat && repeats_by_id[id].is_repeat(received.topic, received.message)) {
      continue;
    }
    patterns.insert(pattern);
  }
  return patterns;
}

bool is_replay(const Json& message) { return message.is_object() && message.value("writer", "") == "replay"; }

std::optional<std::string> call_callback(const Bus::Callback& callback, const ReceivedMessage& received) {
  try {
    callback(received);
  } catch (const std::exception& error) {
    return "callback for " + received.topic + " failed: " + error.what();
  } catch (...) {
    return "callback for " + received.topic + " failed";
  }
  return std::nullopt;
}

}  // namespace ondos::detail
