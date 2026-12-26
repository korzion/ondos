// detail::patterns_of_copy: which patterns a copy of a message goes to with MQTT 5 subscription identifiers (#357).
// The cases a real Mosquitto does not produce (one copy with several identifiers) are tested here; the Bus itself is
// tested against a real broker in tests/runtime/bus_test.cpp.
#include <gtest/gtest.h>

#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "bus_rules.h"
#include "ondos/generated/topics.h"
#include "ondos/topic_info.h"

namespace ondos {
namespace {

using Patterns = std::set<std::string>;

const std::map<std::string, std::uint32_t> kIds{{"vision/ball", 1}, {"vision/#", 2}, {"+/ball", 3}};

ReceivedMessage ball(std::uint64_t seq, bool is_retained = false) {
  ReceivedMessage received;
  received.topic = std::string(topics::kVisionBall);
  received.message = Json{{"writer", "vision"}, {"seq", seq}, {"timestamp_s", 1.0 + static_cast<double>(seq)}};
  received.is_retained = is_retained;
  return received;
}

const TopicInfo& info_of(std::string_view topic) {
  const TopicInfo* info = find_topic(topic);
  EXPECT_NE(info, nullptr);
  return *info;
}

TEST(PatternsOfCopy, OneCopyWithSeveralIdentifiersGoesToEachOfTheirPatterns) {
  std::map<std::uint32_t, detail::RepeatFilter> repeats;
  EXPECT_EQ(detail::patterns_of_copy(kIds, {1, 2, 3}, info_of(topics::kVisionBall), ball(1), repeats),
            (Patterns{"vision/ball", "vision/#", "+/ball"}));
}

TEST(PatternsOfCopy, OneCopyPerSubscriptionGoesToItsOwnPattern) {
  std::map<std::uint32_t, detail::RepeatFilter> repeats;
  EXPECT_EQ(detail::patterns_of_copy(kIds, {2}, info_of(topics::kVisionBall), ball(1), repeats),
            Patterns{"vision/#"});
}

TEST(PatternsOfCopy, AnIdentifierOfAnUnsubscribedPatternIsLeftOut) {
  std::map<std::uint32_t, detail::RepeatFilter> repeats;
  EXPECT_EQ(detail::patterns_of_copy(kIds, {2, 9}, info_of(topics::kVisionBall), ball(1), repeats),
            Patterns{"vision/#"});
  EXPECT_TRUE(detail::patterns_of_copy(kIds, {9}, info_of(topics::kVisionBall), ball(2), repeats).empty());
}

TEST(PatternsOfCopy, TheRepeatFilterIsPerSubscription) {
  std::map<std::uint32_t, detail::RepeatFilter> repeats;
  const auto& info = info_of(topics::kVisionBall);
  // The copy for the second subscription is not a repeat of the copy for the first.
  EXPECT_EQ(detail::patterns_of_copy(kIds, {1}, info, ball(1), repeats), Patterns{"vision/ball"});
  EXPECT_EQ(detail::patterns_of_copy(kIds, {2}, info, ball(1), repeats), Patterns{"vision/#"});
  // A QoS 1 redelivery of a copy is: for one subscription, or only for those of a copy that had it already.
  EXPECT_TRUE(detail::patterns_of_copy(kIds, {1}, info, ball(1), repeats).empty());
  EXPECT_EQ(detail::patterns_of_copy(kIds, {1, 3}, info, ball(1), repeats), Patterns{"+/ball"});
}

TEST(PatternsOfCopy, ARetainedMessageIsNeverARepeat) {
  std::map<std::uint32_t, detail::RepeatFilter> repeats;
  const auto& info = info_of(topics::kVisionBall);
  EXPECT_EQ(detail::patterns_of_copy(kIds, {1}, info, ball(1, true), repeats), Patterns{"vision/ball"});
  EXPECT_EQ(detail::patterns_of_copy(kIds, {1}, info, ball(1, true), repeats), Patterns{"vision/ball"});
}

TEST(PatternsOfCopy, AJpegIsNeverARepeat) {
  std::map<std::uint32_t, detail::RepeatFilter> repeats;
  ReceivedMessage image;
  image.topic = std::string(topics::kVisionImage);
  const std::map<std::string, std::uint32_t> ids{{"vision/image", 1}, {"vision/#", 2}};
  EXPECT_EQ(detail::patterns_of_copy(ids, {1}, info_of(topics::kVisionImage), image, repeats),
            Patterns{"vision/image"});
  EXPECT_EQ(detail::patterns_of_copy(ids, {1}, info_of(topics::kVisionImage), image, repeats),
            Patterns{"vision/image"});
}

}  // namespace
}  // namespace ondos
