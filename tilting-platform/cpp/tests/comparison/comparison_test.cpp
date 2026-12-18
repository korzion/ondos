// Replays the scenarios of python_bridge_golden.json (written by make_golden.py from the Python bridge) on the C++
// bridge and compares, step by step, the bytes written to the serial port and the messages published on the bus.
#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "../bridge_fixture.h"
#include "ondos/generated/topics.h"

namespace ondos::bridge {
namespace {

using std::chrono::milliseconds;

const std::vector<std::string> kBridgeTopics = {
    std::string(topics::kPlatformState), std::string(topics::kGloveState),
    topics::variables_spec(kPlatformKey), topics::variables_spec(kGloveKey)};
const std::vector<std::string> kEnvelopeFields = {"timestamp_s", "seq", "version", "writer"};

Json read_golden() {
  std::ifstream file(ONDOS_BRIDGE_GOLDEN_FILE);
  if (!file) {
    throw std::runtime_error(std::string("cannot read ") + ONDOS_BRIDGE_GOLDEN_FILE);
  }
  return Json::parse(file);
}

std::string hex_of(const Bytes& bytes) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string text;
  for (const std::uint8_t byte : bytes) {
    text += kDigits[byte >> 4];
    text += kDigits[byte & 0x0F];
  }
  return text;
}

Bytes bytes_of(const std::string& hex) {
  Bytes bytes;
  for (std::size_t index = 0; index + 1 < hex.size(); index += 2) {
    bytes.push_back(static_cast<std::uint8_t>(std::stoi(hex.substr(index, 2), nullptr, 16)));
  }
  return bytes;
}

// The order of the messages of one step is part of the behaviour, so the arrays are compared as they are.
class ComparisonTest : public PlatformBridgeTest, public ::testing::WithParamInterface<std::string> {
 protected:
  void run_step(const Json& input) {
    const std::string operation = input.at("op").get<std::string>();
    if (operation == "start") {
      start_bridge();
    } else if (operation == "bus") {
      FakeWriter& writer = writer_named(input.at("writer").get<std::string>());
      const std::string topic = input.at("topic").get<std::string>();
      writer.send(topic, input.at("fields"), input.at("age_ms").get<double>());
      run_queued();
    } else if (operation == "serial") {
      ports_.deliver(bytes_of(input.at("hex").get<std::string>()));
    } else if (operation == "port_lost") {
      ports_.pull_cable();
    } else if (operation == "port_can_open") {
      ports_.set_can_open(input.at("value").get<bool>());
    } else if (operation == "wait") {
      run_for(milliseconds(input.at("ms").get<int>()));
      run_for(milliseconds(0));  // the timers due at the end of the wait run in it, as in the script
    } else {
      FAIL() << "unknown step " << input;
    }
  }

  // The messages of the bridge since the last call, as {"topic", "fields"} without the envelope.
  Json take_bridge_messages() {
    Json messages = Json::array();
    const auto all = fakes::published();
    for (; messages_seen_ < all.size(); ++messages_seen_) {
      const auto& published = all[messages_seen_];
      const bool is_of_the_bridge =
          std::find(kBridgeTopics.begin(), kBridgeTopics.end(), published.topic) != kBridgeTopics.end();
      if (!is_of_the_bridge) {
        continue;
      }
      Json fields = published.message;
      for (const std::string& name : kEnvelopeFields) {
        fields.erase(name);
      }
      messages.push_back({{"topic", published.topic}, {"fields", fields}});
    }
    return messages;
  }

  FakeWriter& writer_named(const std::string& name) {
    const std::map<std::string, FakeWriter*> writers = {{"game_manager", &game_manager_},
                                                        {"auto_controller", &auto_controller_},
                                                        {"cs_app", &cs_app_},
                                                        {"replay", &replay_}};
    return *writers.at(name);
  }

  std::size_t messages_seen_ = 0;
};

TEST_P(ComparisonTest, TheCppBridgeDoesWhatThePythonBridgeDoes) {
  const Json golden = read_golden();
  for (const Json& scenario : golden.at("scenarios")) {
    if (scenario.at("name").get<std::string>() != GetParam()) {
      continue;
    }
    int number = 0;
    for (const Json& step : scenario.at("steps")) {
      SCOPED_TRACE("step " + std::to_string(number++) + ": " + step.at("in").dump());
      ASSERT_NO_FATAL_FAILURE(run_step(step.at("in")));
      EXPECT_EQ(hex_of(ports_.take_written()), step.at("out").at("serial").get<std::string>());
      EXPECT_EQ(take_bridge_messages(), step.at("out").at("bus"));
    }
    return;
  }
  FAIL() << "no scenario " << GetParam();
}

std::vector<std::string> scenario_names() {
  const Json golden = read_golden();  // a name, not a temporary, so the loop reads a live object
  std::vector<std::string> names;
  for (const Json& scenario : golden.at("scenarios")) {
    names.push_back(scenario.at("name").get<std::string>());
  }
  return names;
}

INSTANTIATE_TEST_SUITE_P(Golden, ComparisonTest, ::testing::ValuesIn(scenario_names()),
                         [](const ::testing::TestParamInfo<std::string>& info) { return info.param; });

}  // namespace
}  // namespace ondos::bridge
