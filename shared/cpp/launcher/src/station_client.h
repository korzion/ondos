// The launcher's own connection to the station broker, as the user "launcher" of shared/bus/station.acl
// (bus fix 1): it follows sys/online/<program> and clears retained topics.
//
// Not the shared Bus: a Bus belongs to one of the runtime programs of IF-03 and publishes its sys/online/<program>,
// and the launcher is not such a program. The launcher publishes nothing but empty retained messages.
//
// Driven by pump() from the launcher's one thread; libmosquitto runs no thread of its own here.
#pragma once

#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <string_view>

struct mosquitto;
struct mosquitto_message;

namespace ondos::launcher {

class StationClient {
 public:
  // broker_port: the station broker's port (shared/interfaces/constants.json); tests give their own broker's.
  explicit StationClient(int broker_port);
  ~StationClient();
  StationClient(const StationClient&) = delete;
  StationClient& operator=(const StationClient&) = delete;
  StationClient(StationClient&&) = delete;
  StationClient& operator=(StationClient&&) = delete;

  // One attempt to reach the broker on the station host of shared/interfaces/constants.json. True if a broker
  // accepted the connection, also one the launcher did not start.
  bool try_connect();

  // Handles the broker traffic for up to timeout; tries to connect again if the connection is down.
  void pump(std::chrono::milliseconds timeout);

  // The broker has accepted the launcher (CONNACK).
  [[nodiscard]] bool is_connected() const;

  // The last sys/online/<program> says true.
  [[nodiscard]] bool is_online(std::string_view program) const;

  // Counts the program as offline until its next sys/online/<program> = true: for a restart, whose new process
  // publishes it again.
  void forget_online(std::string_view program);

  // Sends an empty retained message to the topic. False if libmosquitto refused it; after a lost connection
  // is_connected() is then false until the launcher is connected again.
  [[nodiscard]] bool clear_retained(const std::string& topic);
  [[nodiscard]] bool has_unacknowledged_clears() const;

 private:
  static void on_connect(mosquitto* client, void* self, int result);
  static void on_disconnect(mosquitto* client, void* self, int reason);
  static void on_message(mosquitto* client, void* self, const mosquitto_message* message);
  static void on_publish(mosquitto* client, void* self, int message_id);

  int broker_port_;
  std::unique_ptr<mosquitto, std::function<void(mosquitto*)>> client_;
  bool is_socket_open_ = false;
  bool is_connected_ = false;
  std::map<std::string, bool, std::less<>> online_by_topic_;
  std::set<int> unacknowledged_clears_;
};

}  // namespace ondos::launcher
