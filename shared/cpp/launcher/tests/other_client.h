// Another client on a test broker: it publishes as a program would and sees what the broker keeps.
#pragma once

#include <mosquitto.h>

#include <chrono>
#include <cstddef>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

#include "ondos/generated/topics.h"

namespace ondos::launcher::testing {

class OtherClient {
 public:
  // How long publish_retained() and subscribe() let the broker answer.
  static constexpr std::chrono::milliseconds kAnswerTime{500};

  explicit OtherClient(int port) {
    mosquitto_lib_init();
    client_ = mosquitto_new(nullptr, true, this);
    mosquitto_message_callback_set(client_, [](mosquitto*, void* self, const mosquitto_message* message) {
      static_cast<OtherClient*>(self)->received_[message->topic] =
          std::string(static_cast<const char*>(message->payload), static_cast<std::size_t>(message->payloadlen));
    });
    if (mosquitto_connect(client_, std::string(constants::kBrokerHost).c_str(), port, kKeepAliveS) !=
        MOSQ_ERR_SUCCESS) {
      throw std::runtime_error("cannot connect to the test broker");
    }
  }
  ~OtherClient() {
    mosquitto_destroy(client_);
    mosquitto_lib_cleanup();
  }
  OtherClient(const OtherClient&) = delete;
  OtherClient& operator=(const OtherClient&) = delete;
  OtherClient(OtherClient&&) = delete;
  OtherClient& operator=(OtherClient&&) = delete;

  void publish_retained(std::string_view topic, const std::string& payload) {
    const std::string name(topic);
    mosquitto_publish(client_, nullptr, name.c_str(), static_cast<int>(payload.size()), payload.data(), kQos, true);
    pump(kAnswerTime);
  }

  // A topic or a pattern such as "#".
  void subscribe(std::string_view topic) {
    const std::string name(topic);
    mosquitto_subscribe(client_, nullptr, name.c_str(), kQos);
    pump(kAnswerTime);
  }

  [[nodiscard]] bool has_received(std::string_view topic) const { return received_.count(std::string(topic)) > 0; }

  // The last payload of the topic, if any came.
  [[nodiscard]] std::optional<std::string> payload_of(std::string_view topic) const {
    const auto found = received_.find(std::string(topic));
    if (found == received_.end()) {
      return std::nullopt;
    }
    return found->second;
  }

 private:
  static constexpr int kKeepAliveS = 10;
  static constexpr int kQos = 1;
  static constexpr int kMaxPacketsPerLoop = 1;
  static constexpr std::chrono::milliseconds kPumpStep{20};

  void pump(std::chrono::milliseconds duration) {
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
      mosquitto_loop(client_, static_cast<int>(kPumpStep.count()), kMaxPacketsPerLoop);
    }
  }

  mosquitto* client_ = nullptr;
  std::map<std::string, std::string> received_;  // topic: last payload
};

}  // namespace ondos::launcher::testing
