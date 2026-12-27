#include "state_checks.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <sstream>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/message.h"
#include "ondos/topic_info.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr double kMsPerS = 1000.0;

// What the bridge stamped on a message.
struct Stamp {
  double timestamp_s = 0.0;
  std::int64_t seq = 0;
};

// Why the message is wrong; empty if it is right. The message is a copy, because check_message may change it.
std::string field_error(const std::string& topic, Json message) {
  CheckLog log;
  if (!check_message(topic, message, log)) {
    return log.rejection;
  }
  const std::string writer = message.at("writer").get<std::string>();
  const std::string expected_writer(find_topic(topic)->writer);
  return writer == expected_writer ? "" : "writer is " + writer + ", not " + expected_writer;
}

std::string no_messages_hint(const std::string& topic) {
  if (topic != topics::kGloveState) {
    return "";
  }
  return " (board: is the glove on and paired? pretend_esp32: started with --glove? see fixtures/A-T4/README.md)";
}

// Empty for a message without a number in timestamp_s and an integer in seq. check_fields reports such a message; the
// gap check only skips it.
std::optional<Stamp> stamp_of(const Json& message) {
  if (!message.is_object()) {
    return std::nullopt;
  }
  const auto timestamp_s = message.find("timestamp_s");
  const auto seq = message.find("seq");
  if (timestamp_s == message.end() || !timestamp_s->is_number() || seq == message.end() || !seq->is_number_integer()) {
    return std::nullopt;
  }
  return Stamp{timestamp_s->get<double>(), seq->get<std::int64_t>()};
}

std::vector<Stamp> stamps_of(const Arrivals& arrivals) {
  std::vector<Stamp> stamps;
  for (const ObservedMessage& arrival : arrivals) {
    if (const auto stamp = stamp_of(arrival.message)) {
      stamps.push_back(*stamp);
    }
  }
  return stamps;
}

double largest_stamp_gap_ms(const std::vector<Stamp>& stamps) {
  if (stamps.size() < 2) {
    return 0.0;
  }
  double largest_ms = (stamps[1].timestamp_s - stamps[0].timestamp_s) * kMsPerS;
  for (std::size_t i = 2; i < stamps.size(); ++i) {
    largest_ms = std::max(largest_ms, (stamps[i].timestamp_s - stamps[i - 1].timestamp_s) * kMsPerS);
  }
  return largest_ms;
}

// A seq that goes back (the bridge restarted) is not a lost message.
std::int64_t missing_seq_count(const std::vector<Stamp>& stamps) {
  std::int64_t missing = 0;
  for (std::size_t i = 1; i < stamps.size(); ++i) {
    missing += std::max<std::int64_t>(0, stamps[i].seq - stamps[i - 1].seq - 1);
  }
  return missing;
}

}  // namespace

Arrivals arrivals_between(const std::vector<ObservedMessage>& messages, const std::string& topic,
                          const Window& window) {
  Arrivals arrivals;
  for (const ObservedMessage& message : messages) {
    if (message.topic == topic && message.t_recv_s >= window.start_s && message.t_recv_s <= window.end_s) {
      arrivals.push_back(message);
    }
  }
  return arrivals;
}

CheckResult check_fields(const std::string& topic, const Arrivals& arrivals) {
  const std::string name = topic + ": IF-02 fields";
  if (arrivals.empty()) {
    return {name, false, "no " + topic + " at all" + no_messages_hint(topic)};
  }
  std::size_t wrong_count = 0;
  std::string first_error;
  for (const ObservedMessage& arrival : arrivals) {
    const std::string error = field_error(topic, arrival.message);
    if (error.empty()) {
      continue;
    }
    if (wrong_count == 0) {
      first_error = "; first: " + error;
    }
    ++wrong_count;
  }
  return {name, wrong_count == 0,
          std::to_string(arrivals.size()) + " messages, " + std::to_string(wrong_count) + " wrong" + first_error};
}

CheckResult check_rate(const std::string& topic, const Arrivals& arrivals, const Window& window, double min_rate_hz) {
  const double duration_s = window.end_s - window.start_s;
  const double rate_hz = static_cast<double>(arrivals.size()) / duration_s;
  std::ostringstream detail;
  detail << arrivals.size() << " messages in " << fixed(duration_s, 2) << " s = " << fixed(rate_hz, 1)
         << " Hz (need >= " << min_rate_hz << " Hz)";
  return {topic + ": rate", rate_hz >= min_rate_hz, detail.str()};
}

CheckResult check_gaps(const std::string& topic, const Arrivals& arrivals, const Window& window, double max_gap_ms) {
  double largest_ms = 0.0;
  int too_long_count = 0;
  double previous_s = window.start_s;
  const auto count_gap_until = [&](double time_s) {
    const double gap_ms = (time_s - previous_s) * kMsPerS;
    largest_ms = std::max(largest_ms, gap_ms);
    too_long_count += gap_ms > max_gap_ms ? 1 : 0;
    previous_s = time_s;
  };
  for (const ObservedMessage& arrival : arrivals) {
    count_gap_until(arrival.t_recv_s);
  }
  count_gap_until(window.end_s);

  const std::vector<Stamp> stamps = stamps_of(arrivals);
  std::ostringstream detail;
  detail << "largest " << fixed(largest_ms, 0) << " ms (allowed " << max_gap_ms << " ms), " << too_long_count
         << " above; in the bridge's timestamp_s: largest " << fixed(largest_stamp_gap_ms(stamps), 0) << " ms; "
         << missing_seq_count(stamps) << " seq missing";
  return {topic + ": gaps", too_long_count == 0, detail.str()};
}

}  // namespace ondos::tilting_platform::requirement_tests
