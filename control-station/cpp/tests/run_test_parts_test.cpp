// The parts of run_test that need no broker and no window (#334): the UI log, the button table and the E-T2 timeline.
#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <string>
#include <vector>

#include "ondos/generated/topics.h"
#include "run_test/button_table.h"
#include "run_test/e_t2_timeline.h"
#include "run_test/fixture_lines.h"
#include "run_test/ui_log_reader.h"
#include "run_test_support.h"

namespace ondos::control_station::requirement_tests {
namespace {

namespace fs = std::filesystem;

constexpr double kStepS = 1.5;
constexpr char kGameButtonsLine[] = R"({"t_s":1.0,"kind":"buttons","panel":"start_tab","enabled":["start"]})";
constexpr char kTopBarLine[] = R"({"t_s":2.0,"kind":"buttons","panel":"top_bar","enabled":["e_stop"]})";

class RunTestFiles : public EditedFixture {
 protected:
  RunTestFiles() : EditedFixture("E-T2") {}

  // What build_timeline says about a steps.json with this one step.
  std::string step_problem(const std::string& step) {
    write_text(folder_ / "steps.json", R"({"steps":[)" + step + "]}");
    try {
      build_timeline(context_in(folder_), kStepS);
    } catch (const std::exception& error) {
      return error.what();
    }
    return "";
  }
};

using UiLogReader = RunTestFiles;
using TimelineOfEditedFiles = RunTestFiles;

TEST_F(UiLogReader, LeavesOutALastLineThatIsStillBeingWritten) {
  const fs::path file = folder_ / "log.jsonl";
  write_text(file, std::string(kGameButtonsLine) + "\n{\"t_s\":2.0,\"ki");
  EXPECT_EQ(read_ui_log(file).size(), 1U);
}

TEST_F(UiLogReader, RefusesABrokenLineInTheMiddle) {
  const fs::path file = folder_ / "log.jsonl";
  write_text(file, std::string("{\"t_s\n") + kGameButtonsLine + "\n");
  EXPECT_THROW(read_ui_log(file), std::runtime_error);
}

TEST_F(UiLogReader, IsEmptyWithoutAFile) { EXPECT_TRUE(read_ui_log(folder_ / "none.jsonl").empty()); }

TEST(EnabledButtons, NeedBothPanelsAndJoinThem) {
  const std::vector<Json> log{Json::parse(kGameButtonsLine), Json::parse(kTopBarLine)};
  EXPECT_EQ(enabled_buttons_at(log, 1.5), std::nullopt);
  EXPECT_EQ(enabled_buttons_at(log, 2.0), (ButtonSet{"e_stop", "start"}));
}

TEST(ButtonTable, ResumeNeedsAValidRoute) {
  EXPECT_EQ(expected_buttons(msg::State::kPaused, true),
            (ButtonSet{"calibrate_glove", "e_stop", "read_maze", "resume", "stop"}));
  EXPECT_EQ(expected_buttons(msg::State::kPaused, false),
            (ButtonSet{"calibrate_glove", "e_stop", "read_maze", "stop"}));
}

TEST(Timeline, OfTheFixtureHasOneIntervalPerStepAndValidMessages) {
  const TestContext t = context_in(fixture_folder("E-T2"));
  const Timeline timeline = build_timeline(t, kStepS);
  const std::size_t step_count = t.load_json("steps.json").at("steps").size();
  ASSERT_EQ(timeline.intervals.size(), step_count + 1);
  EXPECT_DOUBLE_EQ(timeline.intervals.back().end_s, static_cast<double>(step_count + 1) * kStepS);
  EXPECT_TRUE(message_problems(timeline.lines).empty());
  EXPECT_TRUE(std::is_sorted(timeline.lines.begin(), timeline.lines.end(),
                             [](const FixtureLine& a, const FixtureLine& b) { return a.t_s < b.t_s; }));
}

TEST(Timeline, OfTheFixtureHasNoValidRouteOnlyUntilTheReset) {
  std::vector<std::size_t> without_route;
  const Timeline timeline = build_timeline(context_in(fixture_folder("E-T2")), kStepS);
  for (std::size_t i = 0; i < timeline.intervals.size(); ++i) {
    if (!timeline.intervals[i].is_route_valid) {
      without_route.push_back(i);
    }
  }
  EXPECT_EQ(without_route, std::vector<std::size_t>{4});  // steps.json: step 4 sets no_path, step 5 resets it
}

TEST_F(TimelineOfEditedFiles, SaysWhatIsWrongWithAStep) {
  EXPECT_NE(step_problem(R"({"jump": 1})").find("exactly one of"), std::string::npos);
  EXPECT_NE(step_problem(R"({"command": "start", "reset": "plan/route"})").find("exactly one of"), std::string::npos);
  EXPECT_NE(step_problem(R"({"reset": "no/topic"})").find("no/topic, which is not a stream"), std::string::npos);
  EXPECT_EQ(step_problem(R"({"command": "set_mode", "mode": "ai"})"), "");
}

TEST_F(TimelineOfEditedFiles, StopsAStreamAtItsStep) {
  EXPECT_EQ(step_problem(R"({"stop_stream": "vision/ball"})"), "");
  const Timeline timeline = build_timeline(context_in(folder_), kStepS);
  for (const FixtureLine& line : timeline.lines) {
    EXPECT_FALSE(line.topic == topics::kVisionBall && line.t_s >= kStepS) << line.t_s;
  }
}

TEST(MessageProblems, NameAnInvalidMessageOnce) {
  const FixtureLine line{0.0, std::string(topics::kCsCommand), {{"cmd", "dance"}}};
  const std::vector<std::string> problems = message_problems({line, line});
  ASSERT_EQ(problems.size(), 1U);
  EXPECT_NE(problems.front().find("dance"), std::string::npos);
}

}  // namespace
}  // namespace ondos::control_station::requirement_tests
