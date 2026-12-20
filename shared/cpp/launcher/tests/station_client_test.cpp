#include "station_client.h"

#include <gtest/gtest.h>

#include <chrono>
#include <functional>
#include <stdexcept>
#include <string>

#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"
#include "other_client.h"
#include "test_broker.h"

namespace ondos::launcher {
namespace {

using std::chrono::milliseconds;
using testing::OtherClient;

constexpr milliseconds kPumpStep{20};
constexpr milliseconds kWaitLimit{5000};

bool pump_until(StationClient& client, const std::function<bool()>& is_done) {
  const auto deadline = std::chrono::steady_clock::now() + kWaitLimit;
  while (!is_done() && std::chrono::steady_clock::now() < deadline) {
    client.pump(kPumpStep);
  }
  return is_done();
}

class StationClientTest : public ::testing::Test {
 protected:
  void SetUp() override {
    if (!ondos::testing::TestBroker::is_available()) {
      GTEST_SKIP() << "no mosquitto program";
    }
    broker_.start();
  }

  void connect(StationClient& client) const {
    ASSERT_TRUE(client.try_connect());
    ASSERT_TRUE(pump_until(client, [&] { return client.is_connected(); }));
  }

  ondos::testing::TestBroker broker_;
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
