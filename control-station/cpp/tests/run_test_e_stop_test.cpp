// The parts of E-T4 that need no broker and no window (#334): its input files and the rules for the E-stop warning.
#include <gtest/gtest.h>

#include <exception>
#include <optional>
#include <string>
#include <vector>

#include "run_test/e_t4_cases.h"
#include "run_test/fixture_lines.h"
#include "run_test/test_inputs.h"
#include "run_test_support.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr double kClickS = 100.0;
constexpr WarningLimits kLimits{1000.0, 0.0, 200.0, 4.0};
const EStopCase kNoAnswer{};
const EStopCase kQuickAnswer{300.0, msg::Writer::kBridge};
const EStopCase kLateAnswer{1500.0, msg::Writer::kBridge};
const EStopCase kLateReplay{1500.0, msg::Writer::kReplay};

double after_click(double ms) { return kClickS + ms / kMsPerS; }

BannerChange on_at(double ms) { return {after_click(ms), true}; }
BannerChange off_at(double ms) { return {after_click(ms), false}; }

// The names of the checks that fail when the app changes the warning like this.
std::vector<std::string> failed(const EStopCase& e_stop_case, const std::vector<BannerChange>& changes) {
  const auto answered_s = e_stop_case.answer_after_ms ? std::optional<double>(after_click(*e_stop_case.answer_after_ms))
                                                      : std::nullopt;
  std::vector<std::string> names;
  for (const CheckResult& result : check_warning(e_stop_case, kClickS, answered_s, changes, kLimits)) {
    if (!result.is_ok) {
      names.push_back(result.name);
    }
  }
  return names;
}

using Names = std::vector<std::string>;

class EditedCases : public EditedFixture {
 protected:
  EditedCases() : EditedFixture("E-T4") {}

  // What load_e_stop_inputs or case_problems says about a cases.json with this one case.
  std::string problem_of(const std::string& e_stop_case) {
    write_text(folder_ / "cases.json", R"({"cases":[)" + e_stop_case + "]}");
    try {
      const std::vector<std::string> problems = case_problems(load_e_stop_inputs(context_in(folder_)), kLimits);
      return problems.empty() ? "" : problems.front();
    } catch (const std::exception& error) {
      return error.what();
    }
  }
};

TEST(EStopCases, OfTheFixtureCanBeUsed) {
  const EStopInputs inputs = load_e_stop_inputs(context_in(fixture_folder("E-T4")));
  EXPECT_EQ(inputs.cases.size(), 5U);
  EXPECT_TRUE(case_problems(inputs, kLimits).empty());
  EXPECT_TRUE(message_problems(platform_messages(inputs.platform_state)).empty());
}

TEST_F(EditedCases, SayWhatIsWrong) {
  EXPECT_NE(problem_of(R"({"answer_after_ms":-1})").find("not inside watch_s"), std::string::npos);
  EXPECT_NE(problem_of(R"({"answer_after_ms":4000})").find("not inside watch_s"), std::string::npos);
  EXPECT_NE(problem_of(R"({"answer_after_ms":990})").find("random"), std::string::npos);
  EXPECT_NE(problem_of(R"({"answer_after_ms":300,"writer":"vision"})").find("bridge or replay"), std::string::npos);
  EXPECT_NE(problem_of(R"({"writer":"replay"})").find("answer_after_ms"), std::string::npos);
  EXPECT_NE(problem_of("").find("no cases"), std::string::npos);
  EXPECT_EQ(problem_of(R"({"answer_after_ms":990,"writer":"replay"})"), "");
}

TEST(EStopCases, NeedAWatchLongerThanTheLatestWarning) {
  EStopInputs inputs;
  inputs.rate_hz = 50.0;
  EXPECT_TRUE(case_problems(inputs, kLimits).empty());
  EXPECT_EQ(case_problems(inputs, {1000.0, 0.0, 200.0, 1.2}).size(), 1U);
}

TEST(EStopWarning, WithoutAnAnswerComesAfterOneSecondAndStays) {
  EXPECT_EQ(failed(kNoAnswer, {on_at(1010.0)}), Names{});
  EXPECT_EQ(failed(kNoAnswer, {on_at(1000.0)}), Names{});
  EXPECT_EQ(failed(kNoAnswer, {on_at(1200.0)}), Names{});
  EXPECT_EQ(failed(kNoAnswer, {on_at(998.0)}), Names{"warning after 1000 ms"});
  EXPECT_EQ(failed(kNoAnswer, {on_at(1202.0)}), Names{"warning after 1000 ms"});
  EXPECT_EQ(failed(kNoAnswer, {}), Names{"warning after 1000 ms"});
  EXPECT_EQ(failed(kNoAnswer, {on_at(1010.0), off_at(2000.0)}), Names{"warning stays on until the end of the watch"});
}

TEST(EStopWarning, DoesNotComeAfterAConfirmationInTime) {
  EXPECT_EQ(failed(kQuickAnswer, {}), Names{});
  EXPECT_EQ(failed(kQuickAnswer, {on_at(1010.0)}), Names{"no warning after a confirmation in time"});
}

TEST(EStopWarning, IsClearedByALateConfirmation) {
  EXPECT_EQ(failed(kLateAnswer, {on_at(1010.0), off_at(1515.0)}), Names{});
  EXPECT_EQ(failed(kLateAnswer, {on_at(1010.0), off_at(1497.0)}), Names{});  // the clocks differ by a few ms
  EXPECT_EQ(failed(kLateAnswer, {on_at(1010.0), off_at(1702.0)}), Names{"warning cleared by the late confirmation"});
  EXPECT_EQ(failed(kLateAnswer, {on_at(1010.0)}), Names{"warning cleared by the late confirmation"});
  EXPECT_EQ(failed(kLateAnswer, {on_at(1010.0), off_at(1200.0)}),
            (Names{"warning stays on until the live confirmation", "warning cleared by the late confirmation"}));
}

TEST(EStopWarning, IsNotClearedByAReplayedConfirmation) {
  EXPECT_EQ(failed(kLateReplay, {on_at(1010.0)}), Names{});
  EXPECT_EQ(failed(kLateReplay, {on_at(1010.0), off_at(1510.0)}),
            Names{"warning stays on until the end of the watch"});
}

TEST(BannerChanges, AreThoseOfTheBannerInTheTime) {
  const std::vector<Json> log{
      Json::parse(R"({"t_s":1.0,"kind":"banner","banner":"e_stop_not_confirmed","is_on":true})"),
      Json::parse(R"({"t_s":2.0,"kind":"click","command":"e_stop"})"),
      Json::parse(R"({"t_s":2.0,"kind":"banner","banner":"replay","is_on":true})"),
      Json::parse(R"({"t_s":3.0,"kind":"banner","banner":"e_stop_not_confirmed","is_on":false})")};
  const auto changes = banner_changes(log, "e_stop_not_confirmed", 1.5, 3.0);
  ASSERT_EQ(changes.size(), 1U);
  EXPECT_FALSE(changes.front().is_on);
}

}  // namespace
}  // namespace ondos::control_station::requirement_tests
