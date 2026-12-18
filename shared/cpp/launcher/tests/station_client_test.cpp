#include "station_client.h"

#include <gtest/gtest.h>
#include <mosquitto.h>

#include <chrono>
#include <functional>
#include <set>
#include <stdexcept>
#include <string>

#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"
#include "test_broker.h"

namespace ondos::launcher {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kPumpStep{20};
constexpr milliseconds kWaitLimit{5000};
// How long a new subscriber waits for a retained message that should not be there.
constexpr milliseconds kNoMessageWait{500};
constexpr int kKeepAliveS = 10;
constexpr int kQos = 1;
constexpr int kMaxPacketsPerLoop = 1;

bool pump_until(StationClient& client, const std::function<bool()>& is_done) {
  const auto deadline = std::chrono::steady_clock::now() + kWaitLimit;
  while (!is_done() && std::chrono::steady_clock::now() < deadline) {
    client.pump(kPumpStep);
  }
  return is_done();
}

// Another client on the test broker: it publishes as a program would and sees what the broker keeps.
class OtherClient {
 public:
  explicit OtherClient(int port) {
    mosquitto_lib_init();
    client_ = mosquitto_new(nullptr, true, this);
    mosquitto_message_callback_set(client_, [](mosquitto*, void* self, const mosquitto_message* message) {
      static_cast<OtherClient*>(self)->topics_received_.insert(message->topic);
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
    pump(kNoMessageWait);
  }

  void subscribe(std::string_view topic) {
    const std::string name(topic);
    mosquitto_subscribe(client_, nullptr, name.c_str(), kQos);
    pump(kNoMessageWait);
  }

  [[nodiscard]] bool has_received(std::string_view topic) const {
    return topics_received_.count(std::string(topic)) > 0;
  }

 private:
  void pump(milliseconds duration) {
    const auto deadline = std::chrono::steady_clock::now() + duration;
    while (std::chrono::steady_clock::now() < deadline) {
      mosquitto_loop(client_, static_cast<int>(kPumpStep.count()), kMaxPacketsPerLoop);
    }
  }

  mosquitto* client_ = nullptr;
  std::set<std::string> topics_received_;
};

class StationClientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    if (!testing::TestBroker::is_available()) {
      GTEST_SKIP() << "no mosquitto program";
    }
    broker_.start();
  }

  void connect(StationClient& client) const {
    ASSERT_TRUE(client.try_connect());
    ASSERT_TRUE(pump_until(client, [&] { return client.is_connected(); }));
  }

  testing::TestBroker broker_;
};

TEST_F(StationClientTest, FollowsTheOnlineTopicOfAProgram) {
  StationClient client(broker_.port());
  connect(client);
  OtherClient program(broker_.port());
  program.publish_retained(topics::sys_online("bridge"), "true");
  EXPECT_TRUE(pump_until(client, [&] { return client.is_online("bridge"); }));
  EXPECT_FALSE(client.is_online("vision"));
  program.publish_retained(topics::sys_online("bridge"), "false");
  EXPECT_TRUE(pump_until(client, [&] { return !client.is_online("bridge"); }));
}

TEST_F(StationClientTest, ClearsARetainedTopic) {
  const std::string topic = topics::variables_spec("vision");
  OtherClient program(broker_.port());
  program.publish_retained(topic, "{}");
  OtherClient earlier_subscriber(broker_.port());
  earlier_subscriber.subscribe(topic);
  ASSERT_TRUE(earlier_subscriber.has_received(topic));  // the broker kept it, so the clear below has work to do
  StationClient client(broker_.port());
  connect(client);
  EXPECT_TRUE(client.clear_retained(topic));
  EXPECT_TRUE(pump_until(client, [&] { return !client.has_unacknowledged_clears(); }));
  OtherClient later_subscriber(broker_.port());
  later_subscriber.subscribe(topic);
  EXPECT_FALSE(later_subscriber.has_received(topic));
}

TEST_F(StationClientTest, FindsNoBrokerOnAFreePort) {
  broker_.stop();
  StationClient client(broker_.port());
  EXPECT_FALSE(client.try_connect());
}

TEST(StationClient, RefusesToClearATopicThatIsNotRetained) {
  ASSERT_FALSE(find_topic(topics::kCsCommand)->retained);
  StationClient client(constants::kBrokerTcpPort);
  EXPECT_THROW(static_cast<void>(client.clear_retained(std::string(topics::kCsCommand))), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::launcher
