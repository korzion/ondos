// Comparison test of EditMonitor with EditStateFlow (#305, CONTRIBUTING, C++ port).
//
// The Python EditMonitor ran the steps of golden/edit_monitor/python_edit_monitor_golden.json on the frames of the
// EditDetector golden set: hand over a frame and run one round of the thread, a round without a frame, advance the
// clock, set_maze, read_maze, the end of a scan (valid or failed), change a variable. After each step it saved what
// was published and how often a scan was requested, cancelled and the routes stopped (see the README next to it). The
// C++ monitor runs the same steps and must do the same.
#include <gtest/gtest.h>

#include <fstream>
#include <opencv2/core.hpp>
#include <opencv2/imgcodecs.hpp>
#include <optional>
#include <string>
#include <vector>

#include "ondos/json.h"
#include "ondos/maze_grid.h"
#include "ondos/vision/edit_monitor.h"

namespace ondos::vision {
namespace {

constexpr double kStartTimeS = 100.0;

std::string golden_path(const std::string& name) { return std::string(ONDOS_VISION_GOLDEN_DIR) + "/" + name; }

const Json& golden() {
  static const Json data = [] {
    std::ifstream input(golden_path("edit_monitor/python_edit_monitor_golden.json"));
    return Json::parse(input);
  }();
  return data;
}

// The frames and mazes are those of the EditDetector golden set.
cv::Mat frame_named(const std::string& name) {
  return cv::imread(golden_path("edit_detector/" + name + ".png"), cv::IMREAD_UNCHANGED);
}

MazeGrid maze_named(const std::string& name) { return MazeGrid::load(golden_path("edit_detector/" + name + ".json")); }

EditSettings settings_from(const Json& values) {
  EditSettings settings;
  settings.edit_detection_enabled = values.at("edit_detection_enabled");
  settings.occluded_frames = values.at("occluded_frames");
  settings.edit_min_area_mm2 = values.at("edit_min_area_mm2");
  settings.edit_enter_frames = values.at("edit_enter_frames");
  settings.edit_clear_time_s = values.at("edit_clear_time_s");
  settings.ball_diameter_mm = values.at("ball_diameter_mm");
  return settings;
}

std::optional<msg::EditReason> reason_from(const Json& text) {
  if (text.is_null()) {
    return std::nullopt;
  }
  msg::EditReason reason{};
  EXPECT_TRUE(msg::from_string(text.get<std::string>(), reason)) << text;
  return reason;
}

void expect_same_published(const std::vector<msg::VisionEditState>& actual, const Json& expected,
                           const std::string& where) {
  ASSERT_EQ(actual.size(), expected.size()) << where;
  for (std::size_t i = 0; i < actual.size(); ++i) {
    EXPECT_EQ(std::string(msg::to_string(actual[i].state)), expected[i].at("state").get<std::string>()) << where;
    EXPECT_EQ(actual[i].reason, reason_from(expected[i].at("reason"))) << where;
    const Json& maze_id = expected[i].at("maze_id");
    EXPECT_EQ(actual[i].maze_id, maze_id.is_null() ? std::nullopt : std::optional<std::string>(maze_id)) << where;
    EXPECT_FALSE(actual[i].game_id) << where;
  }
}

TEST(EditMonitorComparison, SamePublishedStatesAndRequestsAsPythonStepByStep) {
  for (const auto& scenario : golden().at("scenarios")) {
    Json settings_json = scenario.at("settings");
    EditSettings settings = settings_from(settings_json);
    double now_s = kStartTimeS;
    std::vector<msg::VisionEditState> published;
    int scan_requests = 0;
    int cancels = 0;
    int route_stops = 0;
    EditMonitorActions actions{[&published](const msg::VisionEditState& fields) { published.push_back(fields); },
                               [&scan_requests] { ++scan_requests; }, [&cancels] { ++cancels; },
                               [&route_stops] { ++route_stops; }};
    EditMonitor monitor(settings, cv::Size2d(scenario.at("plate_size_mm")[0], scenario.at("plate_size_mm")[1]),
                        actions, [&now_s] { return now_s; });
    monitor.start();
    monitor.stop();  // the first publish only: the steps run the rounds of the thread themselves
    const std::string name = scenario.at("name");
    expect_same_published(published, scenario.at("first_published"), name + ", start");
    int step_number = 0;
    for (const auto& step : scenario.at("steps")) {
      const std::string op = step.at("op");
      const std::string where = name + ", step " + std::to_string(step_number++) + " (" + op + ")";
      const auto before = published.size();
      if (op == "submit") {
        std::optional<BoardPoint> ball_mm;
        if (!step.at("ball").is_null()) {
          ball_mm = BoardPoint{step.at("ball")[0], step.at("ball")[1]};
        }
        const cv::Mat frame = step.at("frame").is_null() ? cv::Mat() : frame_named(step.at("frame"));
        monitor.submit(frame, step.at("markers"), ball_mm, settings, now_s);
        monitor.process_pending();
      } else if (op == "process") {
        monitor.process_pending();
      } else if (op == "clock") {
        now_s += step.at("advance_s").get<double>();
      } else if (op == "set_maze") {
        monitor.set_maze(maze_named(step.at("maze")));
      } else if (op == "manual") {
        monitor.begin_manual_scan();
      } else if (op == "succeeded") {
        monitor.scan_succeeded(step.at("maze_id"), step.at("has_path"));
      } else if (op == "failed") {
        monitor.scan_failed(reason_from(step.at("reason")));
      } else if (op == "variables") {
        settings_json.update(step.at("values"));
        settings = settings_from(settings_json);
      }
      expect_same_published({published.begin() + static_cast<std::ptrdiff_t>(before), published.end()},
                            step.at("published"), where);
      EXPECT_EQ(scan_requests, step.at("scan_requests").get<int>()) << where;
      EXPECT_EQ(cancels, step.at("cancels").get<int>()) << where;
      EXPECT_EQ(route_stops, step.at("route_stops").get<int>()) << where;
    }
  }
}

}  // namespace
}  // namespace ondos::vision
