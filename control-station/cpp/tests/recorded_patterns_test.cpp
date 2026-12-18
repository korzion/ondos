// The Recorder records every topic of shared/interfaces/topics.json except vision/image (IF-09). The expected
// patterns are computed here from topics.json, so a topic that is added there and not to recorded_patterns() fails
// this test (as sys/reply/{program} would have been missed).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <string>
#include <string_view>

#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "recorder/recorder.h"

namespace ondos::control_station {
namespace {

// A family such as cs/variables/{key} is subscribed to as cs/variables/+.
std::string as_mqtt_pattern(const std::string& topic_name) {
  static const std::regex placeholder("\\{[^}]+\\}");
  return std::regex_replace(topic_name, placeholder, "+");
}

std::set<std::string> expected_patterns() {
  std::ifstream input(std::filesystem::path(ONDOS_INTERFACES_DIR) / "topics.json", std::ios::binary);
  const Json table = Json::parse(input);
  std::set<std::string> patterns;
  for (const Json& topic : table.at("topics")) {
    const std::string name = topic.at("name").get<std::string>();
    if (name != topics::kVisionImage) {
      patterns.insert(as_mqtt_pattern(name));
    }
  }
  return patterns;
}

TEST(RecordedPatterns, AreEveryTopicOfTheTopicTableExceptTheCameraImage) {
  const std::vector<std::string_view> recorded = recorded_patterns();
  const std::set<std::string> recorded_set(recorded.begin(), recorded.end());
  EXPECT_EQ(recorded_set, expected_patterns());
}

TEST(RecordedPatterns, HaveNoPatternTwice) {
  const std::vector<std::string_view> recorded = recorded_patterns();
  const std::set<std::string_view> recorded_set(recorded.begin(), recorded.end());
  EXPECT_EQ(recorded.size(), recorded_set.size());
}

TEST(RecordedPatterns, NeverIncludeTheCameraImage) {
  for (const std::string_view pattern : recorded_patterns()) {
    EXPECT_NE(pattern, topics::kVisionImage);
  }
}

}  // namespace
}  // namespace ondos::control_station
