// TestLog (off without its environment variable, file emptied at start, one JSON object per line) and the UI log
// lines that E-T2, E-T3, E-T4 and E-T16 read.
#include "app/test_log.h"

#include <gtest/gtest.h>

#include <fstream>
#include <string>
#include <vector>

#include "app/ui_log.h"
#include "cs_app_test_support.h"
#include "ondos/fakes/fakes.h"

namespace ondos::control_station {
namespace {

class TestLogTest : public ::testing::Test {
 protected:
  void SetUp() override { fakes::reset(); }  // now_s() at kStartTimeS

  TemporaryFile file_{"log.jsonl"};
};

TEST_F(TestLogTest, IsOffWithoutItsEnvironmentVariable) {
  const TestLog log = TestLog::from_environment("ONDOS_CS_APP_TEST_LOG_THAT_IS_NEVER_SET");
  EXPECT_FALSE(log.is_on());
}

TEST_F(TestLogTest, AnOffLogWritesNothing) {
  TestLog log;
  log.write_line(Json{{"kind", "click"}});
  EXPECT_FALSE(log.is_on());
}

TEST_F(TestLogTest, EmptiesTheFileAtStartAndWritesOneJsonObjectPerLine) {
  std::ofstream(file_.path()) << "a line of an earlier run\n";
  TestLog log(file_.path());
  log.write_line(Json{{"kind", "click"}, {"command", "start"}});
  log.write_line(Json{{"kind", "click"}, {"command", "pause"}});

  const std::vector<Json> lines = file_.json_lines();  // read while the log is open: every line is flushed
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0].at("command"), "start");
  EXPECT_EQ(lines[1].at("command"), "pause");
}

TEST_F(TestLogTest, ButtonsAreLoggedOnlyWhenTheyChange) {
  UiLog log{TestLog(file_.path())};
  log.log_buttons(ButtonPanel::kGamePanel, {});
  log.log_buttons(ButtonPanel::kGamePanel, {"start", "set_mode"});
  log.log_buttons(ButtonPanel::kGamePanel, {"start", "set_mode"});
  log.log_buttons(ButtonPanel::kTopBar, {"e_stop"});

  const std::vector<Json> lines = file_.json_lines();
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[1], (Json{{"t_s", fakes::kStartTimeS},
                            {"kind", "buttons"},
                            {"panel", "game_panel"},
                            {"enabled", {"start", "set_mode"}}}));
  EXPECT_EQ(lines[2].at("panel"), "top_bar");
}

TEST_F(TestLogTest, EveryClickIsLogged) {
  UiLog log{TestLog(file_.path())};
  log.log_click("e_stop");
  log.log_click("e_stop");
  const std::vector<Json> lines = file_.json_lines();
  ASSERT_EQ(lines.size(), 2U);
  EXPECT_EQ(lines[0], (Json{{"t_s", fakes::kStartTimeS}, {"kind", "click"}, {"command", "e_stop"}}));
}

TEST_F(TestLogTest, BannersAreLoggedOnTheirFirstCallAndOnEveryChange) {
  UiLog log{TestLog(file_.path())};
  log.log_banner("ball_not_visible", false);
  log.log_banner("ball_not_visible", false);
  log.log_banner("ball_not_visible", true);
  log.log_banner("replay", false);

  const std::vector<Json> lines = file_.json_lines();
  ASSERT_EQ(lines.size(), 3U);
  EXPECT_EQ(lines[1],
            (Json{{"t_s", fakes::kStartTimeS}, {"kind", "banner"}, {"banner", "ball_not_visible"}, {"is_on", true}}));
}

TEST_F(TestLogTest, TheLayoutLineListsTheTopBarAndThePanels) {
  UiLog log{TestLog(file_.path())};
  log.log_layout({"E-STOP"}, {{"Game", {"<select>", "Set mode"}}, {"Camera", {}}});

  const std::vector<Json> lines = file_.json_lines();
  ASSERT_EQ(lines.size(), 1U);
  EXPECT_EQ(lines[0], (Json{{"t_s", fakes::kStartTimeS},
                            {"kind", "layout"},
                            {"top_bar", {"E-STOP"}},
                            {"panels",
                             {Json{{"title", "Game"}, {"controls", {"<select>", "Set mode"}}},
                              Json{{"title", "Camera"}, {"controls", Json::array()}}}}}));
}

}  // namespace
}  // namespace ondos::control_station
