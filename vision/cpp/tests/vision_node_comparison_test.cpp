// Comparison of VisionNode (#300) with the Python VisionNode: the same frames and read_maze commands at the same times
// give the same vision/ball, plan/route, vision/maze, plan/distance_map and vision/event messages.
// tests/golden/vision_node/README.md says how the golden data was made.
#include <gtest/gtest.h>

#include <cmath>
#include <cstdint>
#include <fstream>
#include <map>
#include <opencv2/core.hpp>
#include <optional>
#include <string>
#include <vector>

#include "ondos/clock.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "vision_node_rig.h"

namespace ondos::vision::tests {
namespace {

constexpr double kPositionToleranceMm = 1e-3;                        // as the BallTracker comparison
constexpr double kSpeedToleranceMmS = 30.0 * kPositionToleranceMm;  // a position step over one frame at 30 Hz
constexpr double kOtherTolerance = 1e-6;                             // frame_age_ms
constexpr std::int64_t kChecksumModulus = 1009;
constexpr const char* kScanIdPrefix = "scan-";
const std::vector<std::string> kComparedTopics{"vision/ball", "plan/route", "vision/maze", "plan/distance_map",
                                               "vision/event"};
const std::vector<std::string> kEnvelopeFieldsLeftOut{"timestamp_s", "version", "writer"};

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(std::string(ONDOS_VISION_GOLDEN_DIR) + "/vision_node/python_vision_node_golden.json");
    return Json::parse(input);
  }();
  return data;
}

// The two checksums of the generator: the pixel sum, and the sum of each byte times its index modulo 1009.
std::vector<std::int64_t> checksums_of(const cv::Mat& frame) {
  const cv::Mat flat = frame.reshape(1, 1);
  std::int64_t sum = 0;
  std::int64_t weighted_sum = 0;
  for (int index = 0; index < flat.cols; ++index) {
    const std::int64_t value = flat.at<std::uint8_t>(0, index);
    sum += value;
    weighted_sum += value * (index % kChecksumModulus);
  }
  return {sum, weighted_sum};
}

double tolerance_of(const std::string& field) {
  const auto ends_with = [&field](const std::string& suffix) {
    return field.size() >= suffix.size() && field.compare(field.size() - suffix.size(), suffix.size(), suffix) == 0;
  };
  if (ends_with("_mm_s")) {
    return kSpeedToleranceMmS;
  }
  if (ends_with("_mm")) {
    return kPositionToleranceMm;
  }
  return kOtherTolerance;
}

// The scan ids hold the local time of the clock, which depends on the time zone: they are compared by their order.
class ScanIds {
 public:
  std::string normalised(const std::string& maze_id) {
    if (maze_id.rfind(kScanIdPrefix, 0) != 0) {
      return maze_id;
    }
    const auto [found, is_new] = numbers_.emplace(maze_id, numbers_.size() + 1);
    return std::string(kScanIdPrefix) + std::to_string(found->second);
  }

 private:
  std::map<std::string, std::size_t> numbers_;
};

// The differences between two values, as "<where>: <actual> != <expected>"; numbers with the tolerance of their field.
void compare(const Json& actual, const Json& expected, const std::string& where, const std::string& field,
             ScanIds& actual_ids, ScanIds& expected_ids, std::vector<std::string>& differences) {
  if (expected.is_number() && actual.is_number()) {
    if (std::abs(actual.get<double>() - expected.get<double>()) > tolerance_of(field)) {
      differences.push_back(where + ": " + actual.dump() + " != " + expected.dump());
    }
    return;
  }
  if (expected.is_object() && actual.is_object()) {
    for (const auto& [name, value] : expected.items()) {
      if (!actual.contains(name)) {
        differences.push_back(where + "." + name + ": missing");
        continue;
      }
      compare(actual.at(name), value, where + "." + name, name, actual_ids, expected_ids, differences);
    }
    if (actual.size() != expected.size()) {
      differences.push_back(where + ": " + std::to_string(actual.size()) + " fields, Python " +
                            std::to_string(expected.size()));
    }
    return;
  }
  if (expected.is_array() && actual.is_array() && actual.size() == expected.size()) {
    for (std::size_t index = 0; index < expected.size(); ++index) {
      compare(actual[index], expected[index], where + "[" + std::to_string(index) + "]", field, actual_ids,
              expected_ids, differences);
    }
    return;
  }
  if (expected.is_string() && actual.is_string() && field == "maze_id") {
    if (actual_ids.normalised(actual.get<std::string>()) != expected_ids.normalised(expected.get<std::string>())) {
      differences.push_back(where + ": " + actual.dump() + " != " + expected.dump());
    }
    return;
  }
  if (!(actual == expected)) {
    differences.push_back(where + ": " + actual.dump() + " != " + expected.dump());
  }
}

Json without_envelope(Json message) {
  for (const std::string& field : kEnvelopeFieldsLeftOut) {
    message.erase(field);
  }
  return message;
}

TEST(VisionNodeComparison, TheMessagesAreThoseOfPython) {
  const Json& data = golden();
  std::map<std::string, MazeGrid> mazes;
  for (const auto& [maze_id, fields] : data.at("mazes").items()) {
    mazes.emplace(maze_id, MazeGrid::from_json(fields));
  }
  NodeRig rig;
  ASSERT_DOUBLE_EQ(now_s(), data.at("start_s").get<double>()) << "the golden times start at fakes::kStartTimeS";
  ASSERT_DOUBLE_EQ(kArrivalDelayS * 1000.0, data.at("arrival_delay_ms").get<double>());
  rig.variables.apply(Json{{"edit_detection_enabled", false}});  // as the generator: no automatic rescan

  double end_s = 0.0;
  for (const Json& step : data.at("steps")) {
    const double t_s = step.at("t_ms").get<double>() / 1000.0;
    end_s = t_s;
    if (step.at("kind") == "read_maze") {
      rig.command_at(t_s, msg::Command::kReadMaze, std::nullopt);
      continue;
    }
    const Json& ball = step.at("ball_mm");
    const std::optional<BoardPoint> ball_mm =
        ball.is_null() ? std::nullopt
                       : std::optional<BoardPoint>(BoardPoint{ball[0].get<double>(), ball[1].get<double>()});
    const cv::Mat frame = frame_of(mazes.at(step.at("maze").get<std::string>()), ball_mm);
    ASSERT_TRUE(checksums_of(frame) == step.at("frame_checksums").get<std::vector<std::int64_t>>())
        << "the frame at " << step.at("t_ms") << " ms is not the frame Python had";
    rig.frame_at(t_s, frame);
  }
  rig.run_until(end_s + kFramePeriodS);

  for (const std::string& topic : kComparedTopics) {
    const Json& expected = data.at("published").at(topic);
    const std::vector<Json> actual = NodeRig::messages(topic);
    ASSERT_EQ(actual.size(), expected.size()) << topic;
    ScanIds actual_ids;
    ScanIds expected_ids;
    std::vector<std::string> differences;
    for (std::size_t index = 0; index < actual.size(); ++index) {
      compare(without_envelope(actual[index]), without_envelope(expected[index]),
              topic + "[" + std::to_string(index) + "]", "", actual_ids, expected_ids, differences);
    }
    EXPECT_TRUE(differences.empty()) << topic << ": " << differences.size() << " differences, the first "
                                     << (differences.empty() ? "" : differences.front());
  }
}

}  // namespace
}  // namespace ondos::vision::tests
