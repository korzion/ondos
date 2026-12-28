// TopicHealthMonitor on the fake broker: it hears the bus, replayed messages do not count, the health log of E-T6, and
// the panel drawn without a window.
#include "app/topic_health_monitor.h"

#include <gtest/gtest.h>

#include <string>
#include <utility>
#include <vector>

#include "cs_app_test_support.h"
#include "headless_imgui.h"
#include "ondos/clock.h"

namespace ondos::control_station {
namespace {

class TopicHealthMonitorTest : public CsAppTest {
 protected:
  // The monitor subscribes after the other programs connected: their retained sys/online arrives in the loop.
  TopicHealthMonitorTest() { run_for(loop_, kSettle); }

  TopicRow row(std::string_view topic) const {
    for (const TopicRow& shown : monitor_.rows()) {
      if (shown.topic == topic) {
        return shown;
      }
    }
    ADD_FAILURE() << "no row for " << topic;
    return {};
  }

  bool is_online(std::string_view program) const {
    for (const ProgramState& state : monitor_.programs()) {
      if (state.program == program) {
        return state.is_online;
      }
    }
    ADD_FAILURE() << "no program " << program;
    return false;
  }

  TemporaryFile health_log_{"health.jsonl"};
  std::vector<std::pair<std::string, bool>> changes_;
  TopicHealthMonitor monitor_{app_bus_, TestLog(health_log_.path()),
                              [this](std::string_view topic, bool is_missing) {
                                changes_.emplace_back(std::string(topic), is_missing);
                              }};
};

TEST_F(TopicHealthMonitorTest, AMessageFromTheBusFillsItsRow) {
  publish_game_state(msg::State::kReady);
  monitor_.check_topics(now_s());
  EXPECT_EQ(row(topics::kGameState).writer, "game_manager");
  EXPECT_EQ(row(topics::kGameState).seq, "0");
  EXPECT_EQ(row(topics::kGameState).status, "OK");
  EXPECT_FALSE(row(topics::kGameState).is_unhealthy);
}

TEST_F(TopicHealthMonitorTest, ProgramsOnTheBusAreOnline) {
  EXPECT_TRUE(is_online("vision"));
  EXPECT_FALSE(is_online("recorder"));  // no bus of the fixture stands in for it
  vision_.close();
  run_for(loop_, kSettle);
  EXPECT_FALSE(is_online("vision"));
}

TEST_F(TopicHealthMonitorTest, AReplayedMessageDoesNotCount) {
  msg::GloveState glove;
  replay_.publish(glove);
  run_for(loop_, kSettle);
  monitor_.check_topics(now_s());
  EXPECT_EQ(row(topics::kGloveState).writer, "\xE2\x80\x93");
  EXPECT_EQ(row(topics::kGloveState).status, "Missing");
}

TEST_F(TopicHealthMonitorTest, EveryChangeOfAWarningIsLoggedAndReportedOnce) {
  publish_game_state(msg::State::kReady);
  monitor_.check_topics(now_s());
  changes_.clear();
  const std::size_t start_lines = health_log_.json_lines().size();

  run_for(loop_, std::chrono::milliseconds(constants::kGameStateMaxAgeMs));
  const double check_s = now_s();
  monitor_.check_topics(check_s);
  monitor_.check_topics(check_s);

  ASSERT_EQ(changes_, (std::vector<std::pair<std::string, bool>>{{"game/state", true}}));
  const std::vector<Json> lines = health_log_.json_lines();
  ASSERT_EQ(lines.size(), start_lines + 1);
  EXPECT_EQ(lines.back(), (Json{{"t_s", check_s}, {"topic", "game/state"}, {"is_missing", true}}));
}

TEST_F(TopicHealthMonitorTest, ThePanelDraws) {
  HeadlessImGui imgui;
  publish_game_state(msg::State::kReady);
  monitor_.check_topics(now_s());
  const auto draw_panel = [this] {
    ImGui::Begin("TopicHealth");
    monitor_.draw();
    ImGui::End();
  };
  imgui.draw_frame(draw_panel);  // a new window is hidden for its first frame
  imgui.draw_frame(draw_panel);
  EXPECT_GT(ImGui::GetDrawData()->TotalVtxCount, 0);
}

}  // namespace
}  // namespace ondos::control_station
