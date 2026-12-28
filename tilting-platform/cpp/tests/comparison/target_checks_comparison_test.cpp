// The A-T3 checks give the same results as the Python runner's on the states of python_target_checks_golden.json
// (written by make_target_checks_golden.py, issue #293).
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "target_checks.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

Json read_golden() {
  std::ifstream file(std::filesystem::u8path(ONDOS_TARGET_CHECKS_GOLDEN_FILE));
  if (!file) {
    throw std::runtime_error("cannot read " ONDOS_TARGET_CHECKS_GOLDEN_FILE);
  }
  return Json::parse(file);
}

TargetCase target_case_from_golden(const Json& golden_case) {
  TargetCase target_case;
  target_case.name = golden_case.at("name").get<std::string>();
  target_case.target_x_deg = golden_case.at("target").at(0).get<double>();
  target_case.target_y_deg = golden_case.at("target").at(1).get<double>();
  target_case.is_ai_target = golden_case.at("topic") == std::string(topics::kAiTargetTilt);
  return target_case;
}

std::vector<msg::PlatformState> states_from(const Json& golden_states) {
  std::vector<msg::PlatformState> states;
  for (const Json& golden_state : golden_states) {
    msg::PlatformState state;
    if (!from_string(golden_state.at(0).get<std::string>(), state.source)) {
      throw std::runtime_error("unknown source in the golden file");
    }
    state.applied_tilt_x_deg = golden_state.at(1).get<double>();
    state.applied_tilt_y_deg = golden_state.at(2).get<double>();
    states.push_back(state);
  }
  return states;
}

void expect_same(const CheckResult& result, const Json& expected) {
  EXPECT_EQ(result.name, expected.at("name").get<std::string>());
  EXPECT_EQ(result.ok, expected.at("ok").get<bool>());
  EXPECT_EQ(result.detail, expected.at("detail").get<std::string>());
}

TEST(TargetChecksComparison, SameResultsAsPython) {
  const Json golden = read_golden();
  const double max_tilt_deg = golden.at("max_tilt_deg").get<double>();
  const double tolerance_deg = golden.at("tolerance_deg").get<double>();
  ASSERT_FALSE(golden.at("cases").empty());
  for (const Json& golden_case : golden.at("cases")) {
    SCOPED_TRACE(golden_case.at("name").get<std::string>());
    const TargetCase target_case = target_case_from_golden(golden_case);
    const std::vector<msg::PlatformState> states = states_from(golden_case.at("states"));
    expect_same(check_applied(target_case, states, max_tilt_deg, tolerance_deg), golden_case.at("applied"));
    expect_same(check_rejected(target_case, states, tolerance_deg), golden_case.at("rejected"));
  }
}

}  // namespace
}  // namespace ondos::tilting_platform::requirement_tests
