// The cases and checks of A-T3. That the checks agree with the Python runner is in
// comparison/target_checks_comparison_test.cpp.
#include "target_checks.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr double kMaxTiltDeg = 12.0;
constexpr double kToleranceDeg = 0.05;

Json cases_file() {
  std::ifstream file(std::filesystem::u8path(ONDOS_A_T3_CASES_FILE));
  return Json::parse(file);
}

// cases.json with one case, whose key has another value.
Json one_case_with(const std::string& key, const Json& value) {
  Json file = cases_file();
  Json only_case = file.at("cases").at(0);
  only_case[key] = value;
  file["cases"] = Json::array({only_case});
  return file;
}

msg::PlatformState state(msg::PlatformSource source, double x_deg, double y_deg) {
  msg::PlatformState state;
  state.source = source;
  state.applied_tilt_x_deg = x_deg;
  state.applied_tilt_y_deg = y_deg;
  return state;
}

TargetCase ai_target(double x_deg, double y_deg) {
  TargetCase target_case;
  target_case.target_x_deg = x_deg;
  target_case.target_y_deg = y_deg;
  target_case.is_ai_target = true;
  return target_case;
}

TEST(TargetCases, CaseWithoutChangesHasTheDefaults) {
  const TargetCase first = target_cases_from(cases_file()).at(0);
  EXPECT_EQ(first.name, "ai target in ai mode");
  EXPECT_EQ(first.target_x_deg, 5.0);
  EXPECT_EQ(first.target_y_deg, -3.0);
  EXPECT_TRUE(first.is_applied_expected);
  EXPECT_EQ(first.state, msg::State::kPlaying);
  EXPECT_EQ(first.mode, msg::Mode::kAi);
  EXPECT_EQ(first.maze_id, "demo");
  EXPECT_EQ(first.game_state_age_ms, 0.0);
  EXPECT_TRUE(first.is_ai_target);
  EXPECT_FALSE(first.is_replay);
  EXPECT_EQ(first.target_maze_id, "demo");
}

TEST(TargetCases, CaseChangesOnlyWhatIsDifferent) {
  EXPECT_FALSE(target_cases_from(one_case_with("topic", "control/target_tilt")).at(0).is_ai_target);
  EXPECT_TRUE(target_cases_from(one_case_with("writer", "replay")).at(0).is_replay);
  EXPECT_EQ(target_cases_from(one_case_with("game_state_age_ms", 400)).at(0).game_state_age_ms, 400.0);
  EXPECT_EQ(target_cases_from(one_case_with("state", "paused")).at(0).state, msg::State::kPaused);
  const TargetCase other_maze = target_cases_from(one_case_with("target_maze_id", "other")).at(0);
  EXPECT_EQ(other_maze.target_maze_id, "other");
  EXPECT_EQ(other_maze.maze_id, "demo");
}

TEST(TargetCases, UnknownValueIsAnError) {
  const std::vector<std::pair<std::string, Json>> mistakes{{"expect", "aplied"},
                                                           {"state", "play"},
                                                           {"mode", "AI"},
                                                           {"topic", "ai/target"},
                                                           {"writer", "vision"}};
  for (const auto& [key, value] : mistakes) {
    EXPECT_THROW(target_cases_from(one_case_with(key, value)), std::invalid_argument) << key;
  }
}

TEST(TargetCases, FixtureHasAppliedAndRejectedCases) {
  const std::vector<TargetCase> cases = target_cases_from(cases_file());
  const auto applied = std::count_if(cases.begin(), cases.end(), [](const auto& c) { return c.is_applied_expected; });
  EXPECT_GT(applied, 0);
  EXPECT_LT(applied, static_cast<std::ptrdiff_t>(cases.size()));
}

TEST(TargetChecks, AppliedTargetIsClamped) {
  const TargetCase target_case = ai_target(20.0, -18.0);
  EXPECT_TRUE(
      check_applied(target_case, {state(msg::PlatformSource::kAi, 12.0, -12.0)}, kMaxTiltDeg, kToleranceDeg).ok);
  EXPECT_FALSE(
      check_applied(target_case, {state(msg::PlatformSource::kAi, 20.0, -18.0)}, kMaxTiltDeg, kToleranceDeg).ok);
}

TEST(TargetChecks, AppliedTargetMustNotPassTheLimitOnTheWay) {
  const std::vector<msg::PlatformState> states{state(msg::PlatformSource::kAi, 13.0, 0.0),
                                               state(msg::PlatformSource::kAi, 12.0, 0.0)};
  EXPECT_FALSE(check_applied(ai_target(20.0, 0.0), states, kMaxTiltDeg, kToleranceDeg).ok);
}

TEST(TargetChecks, OneStateThatFollowsFailsARejectedCase) {
  std::vector<msg::PlatformState> states(50, state(msg::PlatformSource::kNone, 0.0, 0.0));
  EXPECT_TRUE(check_rejected(ai_target(5.0, 5.0), states, kToleranceDeg).ok);
  states[20] = state(msg::PlatformSource::kAi, 0.0, 0.0);
  EXPECT_FALSE(check_rejected(ai_target(5.0, 5.0), states, kToleranceDeg).ok);
  states[20] = state(msg::PlatformSource::kNone, 0.0, 1.0);
  EXPECT_FALSE(check_rejected(ai_target(5.0, 5.0), states, kToleranceDeg).ok);
}

TEST(TargetChecks, NoPlatformStateFailsBothChecks) {
  EXPECT_FALSE(check_applied(ai_target(0.0, 0.0), {}, kMaxTiltDeg, kToleranceDeg).ok);
  EXPECT_FALSE(check_rejected(ai_target(0.0, 0.0), {}, kToleranceDeg).ok);
}

}  // namespace
}  // namespace ondos::tilting_platform::requirement_tests
