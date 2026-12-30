// The A-T2 checks give the same results as tilting-platform/run_test.py on python_glove_checks_golden.json (#293).
#include <gtest/gtest.h>

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include "glove_checks.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

Json read_golden() {
  std::ifstream file(std::filesystem::u8path(ONDOS_GLOVE_CHECKS_GOLDEN_FILE));
  if (!file) {
    throw std::runtime_error("cannot read " ONDOS_GLOVE_CHECKS_GOLDEN_FILE);
  }
  return Json::parse(file);
}

std::vector<ObservedMessage> samples_from(const Json& list, std::string_view topic) {
  std::vector<ObservedMessage> out;
  out.reserve(list.size());
  for (const Json& item : list) {
    out.push_back({std::string(topic), item.at("msg"), item.at("t_recv_s").get<double>()});
  }
  return out;
}

std::vector<GloveStepWindow> windows_from(const Json& list) {
  std::vector<GloveStepWindow> out;
  out.reserve(list.size());
  for (const Json& item : list) {
    const Json& s = item.at("step");
    GloveStep step{s.at("name").get<std::string>(), s.at("hand_tilt_x_deg").get<double>(),
                   s.at("hand_tilt_y_deg").get<double>(), s.at("hold_s").get<double>()};
    out.push_back(GloveStepWindow{std::move(step), item.at("t_start_s").get<double>(),
                                  item.at("t_end_s").get<double>()});
  }
  return out;
}

TEST(GloveChecksComparison, ExpectedTiltMatchesPython) {
  const Json golden = read_golden();
  ASSERT_FALSE(golden.at("expected_tilt_cases").empty());
  for (const Json& entry : golden.at("expected_tilt_cases")) {
    const double actual = expected_a_t2_tilt(entry.at("hand_deg").get<double>(), entry.at("gain").get<double>(),
                                             entry.at("deadzone_deg").get<double>(),
                                             entry.at("max_tilt_deg").get<double>());
    EXPECT_DOUBLE_EQ(actual, entry.at("expected").get<double>());
  }
}

TEST(GloveChecksComparison, FixtureValidationMatchesPython) {
  const Json golden = read_golden();
  ASSERT_FALSE(golden.at("fixture_cases").empty());
  for (const Json& entry : golden.at("fixture_cases")) {
    SCOPED_TRACE(entry.at("name").get<std::string>());
    const GloveFixtureValidation actual = validate_a_t2_fixture(entry.at("cfg"));
    EXPECT_EQ(actual.ok, entry.at("ok").get<bool>());
    EXPECT_EQ(actual.detail, entry.at("detail").get<std::string>());
  }
}

TEST(GloveChecksComparison, ExtractParamsMatchesPython) {
  const Json golden = read_golden();
  ASSERT_FALSE(golden.at("extract_cases").empty());
  for (const Json& entry : golden.at("extract_cases")) {
    SCOPED_TRACE(entry.at("name").get<std::string>());
    std::vector<ObservedMessage> observed;
    for (const Json& row : entry.at("observed")) {
      observed.push_back({row.at(0).get<std::string>(), row.at(1), row.at(2).get<double>()});
    }
    const auto actual = extract_a_t2_params(observed);
    if (entry.at("result").is_null()) {
      EXPECT_FALSE(actual.has_value());
    } else {
      ASSERT_TRUE(actual.has_value());
      EXPECT_DOUBLE_EQ(actual->max_tilt_deg, entry.at("result").at(0).get<double>());
      EXPECT_DOUBLE_EQ(actual->glove_gain, entry.at("result").at(1).get<double>());
      EXPECT_DOUBLE_EQ(actual->deadzone_deg, entry.at("result").at(2).get<double>());
    }
  }
}

TEST(GloveChecksComparison, ScenariosMatchPython) {
  const Json golden = read_golden();
  const Json& p = golden.at("params");
  const AT2Params params{p.at("max_tilt_deg").get<double>(), p.at("glove_gain").get<double>(),
                         p.at("deadzone_deg").get<double>(), p.at("tolerance_deg").get<double>(),
                         p.at("settle_timeout_s").get<double>()};
  ASSERT_FALSE(golden.at("scenarios").empty());

  for (const Json& scenario : golden.at("scenarios")) {
    SCOPED_TRACE(scenario.at("name").get<std::string>());
    const auto step_windows = windows_from(scenario.at("step_windows"));
    const auto glove_samples = samples_from(scenario.at("glove_samples"), topics::kGloveState);
    const auto platform_samples = samples_from(scenario.at("platform_samples"), topics::kPlatformState);

    const AT2SafetyErrors safety = check_a_t2_safety(glove_samples, platform_samples, params.max_tilt_deg);
    const auto state_err = check_a_t2_state(glove_samples, platform_samples, step_windows.front().t_start_s);
    const auto track_err = check_a_t2_tracking(step_windows, glove_samples, platform_samples, params);

    const Json& exp = scenario.at("expected");
    EXPECT_EQ(safety.schema_errors.empty(), exp.at("schema_ok").get<bool>());
    EXPECT_EQ(safety.fault_errors.empty(), exp.at("fault_ok").get<bool>());
    EXPECT_EQ(safety.bound_errors.empty(), exp.at("bound_ok").get<bool>());
    EXPECT_EQ(state_err.empty(), exp.at("state_ok").get<bool>());
    EXPECT_EQ(track_err.empty(), exp.at("tracking_ok").get<bool>());
    EXPECT_EQ(safety.schema_errors.size(), exp.at("schema_count").get<std::size_t>());
    EXPECT_EQ(safety.fault_errors.size(), exp.at("fault_count").get<std::size_t>());
    EXPECT_EQ(safety.bound_errors.size(), exp.at("bound_count").get<std::size_t>());
    EXPECT_EQ(state_err.size(), exp.at("state_count").get<std::size_t>());
    EXPECT_EQ(track_err.size(), exp.at("tracking_count").get<std::size_t>());
  }
}

}  // namespace
}  // namespace ondos::tilting_platform::requirement_tests
