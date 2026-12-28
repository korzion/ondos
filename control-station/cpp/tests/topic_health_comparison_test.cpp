// Comparison test of TopicHealthMonitor: the C++ class gets the messages of the real TypeScript class at the same times
// and has to show the same texts and turn the same warnings on and off (CONTRIBUTING, "Comparison test"). The
// TypeScript output is in golden/topic_health.
#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <stdexcept>
#include <string>

#include "app/topic_health_monitor.h"
#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

constexpr double kMsPerS = 1000.0;

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/topic_health/ts_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

// What the panel shows, in the shape of the golden "expected" entries.
Json shown(const TopicHealthMonitor& monitor, const Json& missing) {
  Json rows = Json::array();
  for (const TopicRow& row : monitor.rows()) {
    rows.push_back({row.topic, row.writer, row.age, row.max_delay, row.seq, row.status, row.is_unhealthy});
  }
  Json programs = Json::array();
  for (const ProgramState& state : monitor.programs()) {
    programs.push_back(std::string(state.program) + (state.is_online ? ": online" : ": offline"));
  }
  return {{"rows", rows}, {"programs", programs}, {"missing", missing}};
}

void play(const Json& scenario) {
  FakeBrokerReset reset;
  EventLoop loop;
  Bus bus{loop, "cs_app"};
  Json missing = Json::array();
  TopicHealthMonitor monitor(bus, TestLog(), [&missing](std::string_view topic, bool is_missing) {
    missing.push_back({topic, is_missing});
  });
  std::size_t check = 0;
  for (const Json& step : scenario.at("steps")) {
    const double t_s = step[0].get<int>() / kMsPerS;
    const std::string kind = step[1];
    if (kind == "message") {
      monitor.on_message(step[2].get<std::string>(), step[3].get<std::string>(), step[4].get<std::uint64_t>(), t_s);
    } else if (kind == "online") {
      monitor.on_online(step[2].get<std::string>(), step[3].get<bool>());
    } else {
      monitor.check_topics(t_s);
      EXPECT_EQ(shown(monitor, missing), scenario.at("expected").at(check)) << "at " << step[0] << " ms";
      missing = Json::array();
      ++check;
    }
  }
  EXPECT_EQ(check, scenario.at("expected").size());
}

TEST(TopicHealthComparisonTest, ShowsWhatTheTypeScriptMonitorShowed) {
  const Json golden = load_golden();
  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    play(scenario);
  }
}

}  // namespace
}  // namespace ondos::control_station
