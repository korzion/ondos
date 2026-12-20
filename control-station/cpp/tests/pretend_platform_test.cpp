// PretendPlatform publishes platform/state at a fixed rate, with the is_e_stop the test sets (fakes, virtual time,
// no broker).
#include "fixtures/pretend_platform.h"

#include <gtest/gtest.h>

#include <chrono>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "tests/platform_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;
using test_support::platform_messages;
using test_support::run_for;

constexpr double kRateHz = 50.0;
constexpr milliseconds kPeriod{20};
// The tests keep the loop's clock half a period away from the ticks, so that floating-point time cannot decide
// whether a tick at the end of a run_for still counts.
constexpr milliseconds kHalfPeriod{10};
constexpr double kSecondsPerMs = 0.001;
// 60 Hz is 16.67 ms: the loop counts whole milliseconds, so the class has to round to 17, not cut to 16.
constexpr double kRate60Hz = 60.0;
constexpr milliseconds kPeriodAt60Hz{17};
constexpr milliseconds kAwayFromTicksAt60Hz{8};  // a little under half of 17 ms
constexpr int kTicksAt60Hz = 5;
constexpr double kTimeToleranceS = 1e-6;  // a double near 1.8e9 s (Unix time) has steps of about 2e-7 s

// The message without its envelope: the topic's own fields.
Json without_envelope(Json message) {
  for (const char* field : {"timestamp_s", "seq", "version", "writer"}) {
    message.erase(field);
  }
  return message;
}

milliseconds ticks(int count) { return count * kPeriod; }

// The topic's own fields, with a value in every field and is_e_stop = true: the platform must ignore that one.
Json tilted_state() {
  return Json{{"tilt_x_deg", 3.25},
              {"tilt_y_deg", -1.5},
              {"applied_tilt_x_deg", 2.75},
              {"applied_tilt_y_deg", -0.75},
              {"source", "ai"},
              {"mode", "simple"},
              {"mode_button_presses", 7},
              {"is_e_stop", true},
              {"is_laptop_connected", true},
              {"is_glove_connected", true},
              {"fault", "imu"}};
}

// The given fields, with is_e_stop as the test expects it on the bus.
Json expected_fields(bool is_e_stop) {
  Json fields = tilted_state();
  fields["is_e_stop"] = is_e_stop;
  return fields;
}

void expect_live_message(const Json& message, bool is_e_stop) {
  EXPECT_EQ(message["writer"], "bridge");
  EXPECT_EQ(without_envelope(message), expected_fields(is_e_stop));
}

class PretendPlatformTest : public ::testing::Test {
 protected:
  void SetUp() override { fakes::reset(); }

  EventLoop loop_;
};

TEST_F(PretendPlatformTest, At50HzTheFirstMessageComesOnePeriodAfterStartThenOneEveryPeriod) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();

  run_for(loop_, kHalfPeriod);
  EXPECT_TRUE(platform_messages().empty());

  run_for(loop_, kPeriod);
  ASSERT_EQ(platform_messages().size(), 1U);
  const double first_tick_s = fakes::kStartTimeS + kPeriod.count() * kSecondsPerMs;
  EXPECT_NEAR(platform_messages()[0]["timestamp_s"].get<double>(), first_tick_s, kTimeToleranceS);

  run_for(loop_, ticks(49));
  const auto messages = platform_messages();
  ASSERT_EQ(messages.size(), 50U);
  for (std::size_t i = 0; i < messages.size(); ++i) {
    EXPECT_EQ(messages[i]["seq"].get<std::size_t>(), i);
    expect_live_message(messages[i], false);
    if (i > 0) {
      const double gap_s = messages[i]["timestamp_s"].get<double>() - messages[i - 1]["timestamp_s"].get<double>();
      EXPECT_NEAR(gap_s, kPeriod.count() * kSecondsPerMs, kTimeToleranceS);
    }
  }
}

TEST_F(PretendPlatformTest, ThePeriodIsRoundedToWholeMilliseconds) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRate60Hz);
  platform.start();
  run_for(loop_, kAwayFromTicksAt60Hz + kTicksAt60Hz * kPeriodAt60Hz);

  const auto messages = platform_messages();
  ASSERT_EQ(messages.size(), static_cast<std::size_t>(kTicksAt60Hz));
  for (std::size_t i = 1; i < messages.size(); ++i) {
    const double gap_s = messages[i]["timestamp_s"].get<double>() - messages[i - 1]["timestamp_s"].get<double>();
    EXPECT_NEAR(gap_s, kPeriodAt60Hz.count() * kSecondsPerMs, kTimeToleranceS);
  }
}

TEST_F(PretendPlatformTest, ALiveConfirmationShowsFromTheNextMessageUntilRelease) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();
  run_for(loop_, kHalfPeriod + ticks(2));
  platform.confirm(msg::Writer::kBridge);
  run_for(loop_, ticks(2));
  platform.release();
  run_for(loop_, ticks(2));

  const auto messages = platform_messages();
  ASSERT_EQ(messages.size(), 6U);
  const std::vector<bool> expected_is_e_stop = {false, false, true, true, false, false};
  for (std::size_t i = 0; i < messages.size(); ++i) {
    expect_live_message(messages[i], expected_is_e_stop[i]);
  }
}

TEST_F(PretendPlatformTest, AReplayedConfirmationAddsACopyAfterEveryLiveMessage) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();
  run_for(loop_, kHalfPeriod);
  platform.confirm(msg::Writer::kReplay);
  run_for(loop_, ticks(3));

  const auto messages = platform_messages();
  ASSERT_EQ(messages.size(), 6U);
  for (std::size_t i = 0; i < messages.size(); i += 2) {
    const Json& live = messages[i];
    const Json& replayed = messages[i + 1];
    expect_live_message(live, false);
    EXPECT_EQ(replayed["writer"], "replay");
    EXPECT_EQ(replayed["seq"], live["seq"]);
    EXPECT_EQ(replayed["timestamp_s"], live["timestamp_s"]);
    EXPECT_EQ(replayed["version"], live["version"]);
    EXPECT_EQ(without_envelope(replayed), expected_fields(true));
  }
}

TEST_F(PretendPlatformTest, ReleaseEndsTheReplayedCopiesToo) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();
  run_for(loop_, kHalfPeriod);
  platform.confirm(msg::Writer::kReplay);
  run_for(loop_, ticks(2));
  platform.release();
  run_for(loop_, ticks(2));

  const auto messages = platform_messages();
  ASSERT_EQ(messages.size(), 6U);  // two live and two copies, then two live
  EXPECT_EQ(messages[4]["writer"], "bridge");
  EXPECT_EQ(messages[5]["writer"], "bridge");
  EXPECT_EQ(messages[5]["seq"].get<int>(), 3);
}

TEST_F(PretendPlatformTest, NothingIsPublishedWhileTheBrokerIsDownAndSeqStartsAtZeroWhenItComesUp) {
  fakes::set_broker_up(false);
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();
  run_for(loop_, kHalfPeriod + ticks(3));
  EXPECT_TRUE(platform_messages().empty());

  fakes::set_broker_up(true);
  const double up_s = fakes::kStartTimeS + (kHalfPeriod + ticks(3)).count() * kSecondsPerMs;
  run_for(loop_, ticks(2));

  const auto messages = platform_messages();
  ASSERT_EQ(messages.size(), 2U);  // nothing held back from the ticks while it was down
  for (std::size_t i = 0; i < messages.size(); ++i) {
    EXPECT_EQ(messages[i]["seq"].get<std::size_t>(), i);
    EXPECT_GT(messages[i]["timestamp_s"].get<double>(), up_s);
  }
}

TEST_F(PretendPlatformTest, StopEndsTheMessagesAndSaysTheProgramIsOffline) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();
  run_for(loop_, kHalfPeriod + ticks(2));
  ASSERT_EQ(fakes::retained(topics::sys_online("bridge")), Json(true));

  platform.stop();
  run_for(loop_, ticks(5));

  EXPECT_EQ(platform_messages().size(), 2U);
  EXPECT_EQ(fakes::retained(topics::sys_online("bridge")), Json(false));
}

TEST_F(PretendPlatformTest, TheLoopGoesOnWithoutMessagesAfterThePlatformIsDestroyed) {
  {
    PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
    platform.start();
    run_for(loop_, kHalfPeriod + ticks(2));
  }

  EXPECT_NO_THROW(run_for(loop_, ticks(5)));
  EXPECT_EQ(platform_messages().size(), 2U);
}

TEST_F(PretendPlatformTest, StartingTwiceAndStoppingTwiceChangeNothing) {
  PretendPlatform platform(loop_, BusOptions{}, tilted_state(), kRateHz);
  platform.start();
  platform.start();
  run_for(loop_, kHalfPeriod + ticks(3));
  EXPECT_EQ(platform_messages().size(), 3U);  // one timer, not two

  platform.stop();
  EXPECT_NO_THROW(platform.stop());
}

TEST_F(PretendPlatformTest, ARateWithoutAPositivePeriodThrows) {
  const double rates_hz[] = {0.0,
                             -50.0,
                             std::numeric_limits<double>::quiet_NaN(),
                             std::numeric_limits<double>::infinity(),
                             1e6};  // 1 microsecond: rounds to 0 ms
  for (const double rate_hz : rates_hz) {
    EXPECT_THROW(PretendPlatform(loop_, BusOptions{}, tilted_state(), rate_hz), std::invalid_argument)
        << "rate_hz = " << rate_hz;
  }
}

TEST_F(PretendPlatformTest, ARefusedRateNamesPretendPlatform) {
  try {
    PretendPlatform platform(loop_, BusOptions{}, tilted_state(), 0.0);
    FAIL() << "a rate of 0 Hz was accepted";
  } catch (const std::invalid_argument& error) {
    EXPECT_NE(std::string(error.what()).find("PretendPlatform"), std::string::npos) << error.what();
  }
}

}  // namespace
}  // namespace ondos::control_station
