// Contract between the bus and the message structs that gen.py generates (#258).
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/json.h"

namespace ondos {

// Envelope of every JSON message (IF-03); filled in by the Bus.
struct Envelope {
  double timestamp_s = 0.0;
  std::uint64_t seq = 0;
  int version = 1;
  std::string writer;
};

// Result of the Checks rule of IF-07 for one message: out-of-range numbers are clamped with a warning; a malformed
// message (missing field, wrong type) or a value outside its set (cell, id, command name, enum) is rejected.
struct CheckLog {
  std::vector<std::string> warnings;
  std::string rejection;  // empty when the message is accepted

  [[nodiscard]] bool is_rejected() const { return !rejection.empty(); }
};

// Specialised by gen.py for every message struct:
//   template <> struct MessageTraits<msg::VisionBall> {
//     static constexpr std::string_view topic = topics::kVisionBall;
//     static constexpr int version = 1;
//   };
template <typename Message>
struct MessageTraits;

// Defined by gen.py for every message struct. parse_message reads the topic's own fields (not the envelope) and
// applies the checks; it returns no value when the log says rejected. message_fields writes the topic's own fields.
template <typename Message>
std::optional<Message> parse_message(const Json& message, CheckLog& log);

template <typename Message>
Json message_fields(const Message& message);

// A typed message as delivered to a subscriber.
template <typename Message>
struct Delivered {
  Envelope envelope;
  Message message;
  double t_recv_s = 0.0;
  bool is_retained = false;
};

}  // namespace ondos
