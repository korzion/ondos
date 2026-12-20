// Comparison test of PlotsPanel: the C++ classes get the messages of the real TypeScript PlotsTab and Plot at the same
// times and have to show the same charts (CONTRIBUTING, "Comparison test"). The TypeScript output is in
// golden/plots_panel.
#include "app/plots_panel.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

#include "cs_app_test_support.h"
#include "headless_imgui.h"
#include "ondos/clock.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr double kTolerance = 1e-5;  // the golden numbers have 6 decimals

Json load_golden() {
  const std::string path = std::string(ONDOS_GOLDEN_DIR) + "/plots_panel/ts_golden.json";
  std::ifstream file(path);
  if (!file) {
    throw std::runtime_error("cannot open " + path);
  }
  return Json::parse(file);
}

// Plays the steps of one scenario, [t_ms, kind, ...], on a fake broker of its own.
class ScenarioPlayer {
 public:
  ScenarioPlayer(const Json& messages, const std::filesystem::path& log_path)
      : messages_(messages), log_path_(log_path), panel_(app_bus_, DrawLog(TestLog(log_path))) {
    app_bus_.connect();
    sender_.connect();
    run_for(loop_, milliseconds(0));
  }

  void play(const Json& step) {
    const int t_ms = step[0].get<int>();
    run_for(loop_, milliseconds(t_ms - t_ms_));
    t_ms_ = t_ms;
    const std::string kind = step[1];
    if (kind == "online") {
      sender_.publish_raw("sys/online/" + step[2].get<std::string>(), step[3]);
    } else if (kind == "message") {
      last_topic_ = step[2];
      last_message_ = message(step);
      sender_.publish_raw(last_topic_, last_message_);
    } else if (kind == "repeat") {
      sender_.publish_raw(last_topic_, last_message_);
    } else if (kind == "add_field") {
      panel_.add_field(step[2].get<std::string>(), step[3].get<std::string>());
    } else if (kind == "remove_field") {
      panel_.remove_field(step[2].get<std::string>(), step[3].get<std::string>());
    } else if (kind == "draw") {
      draw();
    } else {
      throw std::invalid_argument("unknown step " + kind);
    }
    run_for(loop_, milliseconds(0));  // delivers the message at this time
  }

  [[nodiscard]] std::vector<const Plot*> plots() const { return panel_.plots(); }

  // The last line of every chart in the draw log: the axis as ImPlot showed it.
  [[nodiscard]] std::map<std::string, Json> last_draws() const {
    std::map<std::string, Json> draws;
    std::ifstream file(log_path_);
    std::string line;
    while (std::getline(file, line)) {
      const Json draw = Json::parse(line);
      draws[draw.at("plot")] = draw;
    }
    return draws;
  }

 private:
  Json message(const Json& step) {
    Json fields = messages_.at(step[2].get<std::string>());
    fields.update(step[5]);
    fields["timestamp_s"] = now_s() - step[4].get<double>() / 1000.0;
    fields["seq"] = seq_++;
    fields["version"] = 1;
    fields["writer"] = step[3];
    return fields;
  }

  void draw() {
    imgui_.draw_frame([this] {
      ImGui::SetNextWindowSize({900.0F, 700.0F});
      ImGui::Begin("Plots");
      panel_.draw();
      ImGui::End();
    });
  }

  static BusOptions sender_options() {
    BusOptions options;
    options.announce_online = false;  // the scenario says who is online
    return options;
  }

  const Json& messages_;
  std::filesystem::path log_path_;
  FakeBrokerReset reset_;
  HeadlessImGui imgui_;
  EventLoop loop_;
  Bus app_bus_{loop_, "cs_app"};
  Bus sender_{loop_, "replay", sender_options()};
  PlotsPanel panel_;
  int t_ms_ = 0;
  int seq_ = 0;
  std::string last_topic_;
  Json last_message_;
};

void expect_values(const std::vector<double>& actual, const Json& expected, double offset) {
  ASSERT_EQ(actual.size(), expected.size());
  for (std::size_t i = 0; i < actual.size(); ++i) {
    if (expected[i].is_null()) {
      EXPECT_TRUE(std::isnan(actual[i])) << "value " << i;
    } else {
      EXPECT_NEAR(actual[i] - offset, expected[i].get<double>(), kTolerance) << "value " << i;
    }
  }
}

void expect_charts(const ScenarioPlayer& player, const Json& expected_charts) {
  const std::vector<const Plot*> plots = player.plots();
  const std::map<std::string, Json> draws = player.last_draws();
  ASSERT_EQ(plots.size(), expected_charts.size());
  for (std::size_t i = 0; i < plots.size(); ++i) {
    const Json& expected = expected_charts[i];
    SCOPED_TRACE(expected.at("title").get<std::string>());
    EXPECT_EQ(plots[i]->title(), expected.at("title"));
    const PlotData& shown = plots[i]->shown();
    expect_values(shown.times_s, expected.at("times_s"), fakes::kStartTimeS);
    if (expected.at("times_s").empty()) {
      EXPECT_EQ(draws.count(plots[i]->title()), 0U);
      continue;
    }
    const Json& draw = draws.at(plots[i]->title());
    EXPECT_NEAR(draw.at("x_min_s").get<double>() - fakes::kStartTimeS, expected.at("x_min_s"), kTolerance);
    EXPECT_NEAR(draw.at("x_max_s").get<double>() - fakes::kStartTimeS, expected.at("x_max_s"), kTolerance);
    ASSERT_EQ(shown.series.size(), expected.at("series").size());
    for (std::size_t s = 0; s < shown.series.size(); ++s) {
      EXPECT_EQ(shown.series[s].field, expected.at("series")[s].at("field"));
      expect_values(shown.series[s].values, expected.at("series")[s].at("values"), 0.0);
    }
  }
}

TEST(PlotsPanelComparisonTest, ShowsWhatTheTypeScriptChartsShowed) {
  const Json golden = load_golden();
  ASSERT_FALSE(golden.at("scenarios").empty());
  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    const TemporaryFile log("draw_log.jsonl");
    ScenarioPlayer player(golden.at("messages"), log.path());
    std::size_t draw_count = 0;
    for (const Json& step : scenario.at("steps")) {
      player.play(step);
      if (step[1] == "draw") {
        expect_charts(player, scenario.at("expected").at(draw_count));
        ++draw_count;
      }
    }
    EXPECT_EQ(draw_count, scenario.at("expected").size());
  }
}

TEST(PlotsPanelComparisonTest, ReadsTheUnitFromTheFieldNameAsTheTypeScriptTabDid) {
  const Json golden = load_golden();
  ASSERT_FALSE(golden.at("titles").empty());
  for (const Json& title : golden.at("titles")) {
    const std::string unit = unit_of(title[0].get<std::string>());
    EXPECT_EQ(unit.empty() ? "game/state" : "game/state (" + unit + ")", title[1]) << title[0];
  }
}

}  // namespace
}  // namespace ondos::control_station
