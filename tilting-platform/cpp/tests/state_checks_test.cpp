// The checks of A-T4 on made-up arrivals. That they agree with the Python runner is in
// comparison/state_checks_comparison_test.cpp.
#include "state_checks.h"

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr double kMinRateHz = 48.0;
constexpr double kMaxGapMs = 60.0;
const Window kWindow{100.0, 110.0};
const std::string kTopic(topics::kPlatformState);

Json platform_state(double timestamp_s, int seq) {
  Json message = message_fields(msg::PlatformState{});
  message["timestamp_s"] = timestamp_s;
  message["seq"] = seq;
  message["version"] = 1;
  message["writer"] = "bridge";
  return message;
}

// platform/state at a steady rate from the start of the window.
Arrivals stream(double rate_hz, double seconds) {
  Arrivals arrivals;
  for (int i = 0; i < static_cast<int>(rate_hz * seconds); ++i) {
    const double time_s = kWindow.start_s + (i + 0.5) / rate_hz;
    arrivals.push_back({kTopic, platform_state(time_s, i), time_s});
  }
  return arrivals;
}

bool rate_passes(const Arrivals& arrivals) { return check_rate(kTopic, arrivals, kWindow, kMinRateHz).ok; }
bool gaps_pass(const Arrivals& arrivals) { return check_gaps(kTopic, arrivals, kWindow, kMaxGapMs).ok; }

std::string gaps_detail(const Arrivals& arrivals) { return check_gaps(kTopic, arrivals, kWindow, kMaxGapMs).detail; }

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

TEST(StateChecks, SteadyStreamPasses) {
  const Arrivals arrivals = stream(50, 10);
  EXPECT_TRUE(check_fields(kTopic, arrivals).ok);
  EXPECT_TRUE(rate_passes(arrivals));
  EXPECT_TRUE(gaps_pass(arrivals));
}

TEST(StateChecks, SlowStreamFailsOnlyTheRate) {
  const Arrivals arrivals = stream(40, 10);
  EXPECT_TRUE(check_fields(kTopic, arrivals).ok);
  EXPECT_FALSE(rate_passes(arrivals));
  EXPECT_TRUE(gaps_pass(arrivals));
}

TEST(StateChecks, OneLongGapFailsOnlyTheGaps) {
  Arrivals arrivals = stream(50, 10);
  arrivals.erase(arrivals.begin() + 200, arrivals.begin() + 204);  // 100 ms
  EXPECT_TRUE(rate_passes(arrivals));
  EXPECT_FALSE(gaps_pass(arrivals));
}

TEST(StateChecks, StreamThatStopsFailsRateAndGaps) {
  const Arrivals arrivals = stream(50, 5);
  EXPECT_FALSE(rate_passes(arrivals));
  EXPECT_FALSE(gaps_pass(arrivals));
}

TEST(StateChecks, StreamThatStartsLateFailsTheGaps) {
  Arrivals arrivals = stream(50, 10);
  arrivals.erase(arrivals.begin(), arrivals.begin() + 5);
  EXPECT_FALSE(gaps_pass(arrivals));
}

TEST(StateChecks, NoMessageFailsEveryCheck) {
  EXPECT_FALSE(check_fields(kTopic, {}).ok);
  EXPECT_FALSE(rate_passes({}));
  EXPECT_FALSE(gaps_pass({}));
}

TEST(StateChecks, MissingGloveStateSaysWhatToLookAt) {
  EXPECT_TRUE(contains(check_fields(std::string(topics::kGloveState), {}).detail, "--glove"));
  EXPECT_FALSE(contains(check_fields(kTopic, {}).detail, "--glove"));
}

TEST(StateChecks, WrongMessageFailsOnlyTheFields) {
  Json missing_field = platform_state(100.15, 7);
  missing_field.erase("source");
  Json wrong_writer = platform_state(100.15, 7);
  wrong_writer["writer"] = "vision";
  for (const Json& wrong : {missing_field, wrong_writer, Json::binary({'{'}), Json(nullptr), Json("text")}) {
    Arrivals arrivals = stream(50, 10);
    arrivals[7].message = wrong;
    const CheckResult fields = check_fields(kTopic, arrivals);
    EXPECT_FALSE(fields.ok);
    EXPECT_TRUE(contains(fields.detail, "500 messages, 1 wrong; first: ")) << fields.detail;
    EXPECT_TRUE(rate_passes(arrivals));
    EXPECT_TRUE(gaps_pass(arrivals));
  }
}

TEST(StateChecks, CountsMissingSeqNumbers) {
  Arrivals arrivals = stream(50, 10);
  arrivals.erase(arrivals.begin() + 100);
  arrivals.erase(arrivals.begin() + 300);
  EXPECT_TRUE(contains(gaps_detail(arrivals), "; 2 seq missing")) << gaps_detail(arrivals);
}

TEST(StateChecks, SeqThatStartsAgainIsNotMissing) {
  Arrivals arrivals = stream(50, 10);
  for (int i = 250; i < 500; ++i) {
    arrivals[static_cast<std::size_t>(i)].message["seq"] = i - 250;
  }
  EXPECT_TRUE(contains(gaps_detail(arrivals), "; 0 seq missing")) << gaps_detail(arrivals);
}

TEST(StateChecks, ArrivalsBetweenKeepsTheTopicInsideTheWindow) {
  const std::vector<ObservedMessage> messages{
      {kTopic, 1, 99.9}, {kTopic, 2, 100.0}, {"glove/state", 3, 105.0}, {kTopic, 4, 110.0}, {kTopic, 5, 110.1}};
  const Arrivals arrivals = arrivals_between(messages, kTopic, kWindow);
  ASSERT_EQ(arrivals.size(), 2U);
  EXPECT_EQ(arrivals[0].message, 2);
  EXPECT_EQ(arrivals[1].message, 4);
}

}  // namespace
}  // namespace ondos::tilting_platform::requirement_tests
