// Test helper for the Station tests: stands in for a station program.
//   fake_program <broker port> <program id> <exit after ms, 0 = never> [retained topics...] [-- arguments...]
// It prints "started with:" and the arguments after "--", connects to the broker with the Last Will
// sys/online/<program> = false, publishes {} retained on each topic and then sys/online/<program> = true, and runs
// until it is stopped or the time is over. It then ends without a clean disconnect, so the broker sends the Last Will,
// and exits with kExitAfterTime, or with 0 if the first argument after "--" is "closed", as an app that was closed.
#include <mosquitto.h>

#include <chrono>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/generated/topics.h"

namespace {

constexpr int kExitAfterTime = 7;
constexpr std::string_view kClosedArgument = " closed";
constexpr int kExitUsage = 2;
constexpr int kExitNoBroker = 3;
constexpr int kFirstTopicArgument = 4;
constexpr int kKeepAliveS = 10;
constexpr int kQos = 1;
constexpr int kLoopTimeoutMs = 50;
constexpr int kMaxPacketsPerLoop = 1;
constexpr std::string_view kEmptyObject = "{}";
constexpr std::string_view kOnline = "true";
constexpr std::string_view kOffline = "false";

void publish_retained(mosquitto* client, const std::string& topic, std::string_view payload) {
  mosquitto_publish(client, nullptr, topic.c_str(), static_cast<int>(payload.size()), payload.data(), kQos, true);
}

int run(int port, const std::string& program, long long exit_after_ms, const std::vector<std::string>& topics) {
  mosquitto* client = mosquitto_new(nullptr, true, nullptr);
  const std::string online_topic = ondos::topics::sys_online(program);
  mosquitto_will_set(client, online_topic.c_str(), static_cast<int>(kOffline.size()), kOffline.data(), kQos, true);
  const std::string host(ondos::constants::kBrokerHost);
  if (mosquitto_connect(client, host.c_str(), port, kKeepAliveS) != MOSQ_ERR_SUCCESS) {
    std::cerr << "no broker on port " << port << std::endl;
    mosquitto_destroy(client);
    return kExitNoBroker;
  }
  for (const auto& topic : topics) {
    publish_retained(client, topic, kEmptyObject);
  }
  publish_retained(client, online_topic, kOnline);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(exit_after_ms);
  while (exit_after_ms == 0 || std::chrono::steady_clock::now() < deadline) {
    mosquitto_loop(client, kLoopTimeoutMs, kMaxPacketsPerLoop);
  }
  mosquitto_destroy(client);  // closes the connection without a DISCONNECT: the broker sends the Last Will
  return kExitAfterTime;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc < kFirstTopicArgument) {
    std::cerr << "usage: fake_program <broker port> <program id> <exit after ms> [topics...] [-- arguments...]\n";
    return kExitUsage;
  }
  std::vector<std::string> topics;
  std::string arguments;
  bool is_after_separator = false;
  for (int index = kFirstTopicArgument; index < argc; ++index) {
    const std::string argument = argv[index];
    if (!is_after_separator && argument == "--") {
      is_after_separator = true;
    } else if (is_after_separator) {
      arguments += " " + argument;
    } else {
      topics.push_back(argument);
    }
  }
  std::cout << "started with:" << arguments << std::endl;
  mosquitto_lib_init();
  const int exit_code = run(std::stoi(argv[1]), argv[2], std::stoll(argv[3]), topics);
  mosquitto_lib_cleanup();
  return exit_code == kExitAfterTime && arguments == kClosedArgument ? 0 : exit_code;
}
