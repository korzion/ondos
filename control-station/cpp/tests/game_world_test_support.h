// What the GameWorld tests share: the example messages it starts from and reading what reached the broker.
#pragma once

#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/json.h"

namespace ondos::control_station::test_support {

// The world topics' own fields from a JSON file of {"topic": ..., "msg": {...}} examples, without the envelope.
inline Json world_examples(const std::string& examples_path) {
  std::ifstream file(examples_path);
  if (!file) {
    throw std::runtime_error("cannot open " + examples_path);
  }
  const Json examples_file = Json::parse(file);
  Json examples = Json::object();
  for (const Json& example : examples_file.at("examples")) {
    const std::string topic = example.at("topic");
    if (examples.contains(topic) || !example.at("msg").is_object()) {
      continue;
    }
    Json fields = example.at("msg");
    for (const char* envelope_field : {"timestamp_s", "seq", "version", "writer"}) {
      fields.erase(envelope_field);
    }
    examples[topic] = fields;
  }
  return examples;
}

// Every message the broker received on the topic, oldest first, envelope included.
inline std::vector<Json> messages_on(std::string_view topic) {
  std::vector<Json> messages;
  for (const auto& published : fakes::published()) {
    if (published.topic == topic) {
      messages.push_back(published.message);
    }
  }
  return messages;
}

}  // namespace ondos::control_station::test_support
