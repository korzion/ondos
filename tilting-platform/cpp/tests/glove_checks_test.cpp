// Offline unit tests for the A-T2 checks in tilting-platform/cpp/run_test/glove_checks.cpp (A-R2, #293).
// Ports tilting-platform/tests/test_a_t2.py to C++ with GoogleTest.
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <map>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include "glove_checks.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

// Hand-calculated expected plate tilts for fixtures/A-T2/glove_data.json with max_tilt=12.0, gain=1.0, deadzone=2.0.
const std::map<std::string, std::pair<double, double>>& hand_calculated_targets() {
  static const std::map<std::string, std::pair<double, double>> kTargets{
      {"level_start", {0.0, 0.0}},         {"inside_deadzone", {0.0, 0.0}},
      {"plus_x", {8.0, 0.0}},              {"minus_x", {-8.0, 0.0}},
      {"plus_y", {0.0, 8.0}},              {"minus_y", {0.0, -8.0}},
      {"diagonal_pos_neg", {6.0, -6.0}},   {"over_limit_clamped", {12.0, -12.0}},
      {"level_end", {0.0, 0.0}},
  };
  return kTargets;
}

Json load_default_fixture() {
  std::ifstream file(std::filesystem::u8path(ONDOS_A_T2_FIXTURE_FILE));
  if (!file) {
    throw std::runtime_error("cannot read " ONDOS_A_T2_FIXTURE_FILE);
  }
  return Json::parse(file);
}

ObservedMessage make_glove_sample(double t_s, double hx_deg, double hy_deg, bool connected = true,
                                  bool calibrated = true, const std::string& writer = "bridge") {
  Json msg = {
      {"timestamp_s", t_s},
      {"seq", static_cast<std::int64_t>(std::llround(t_s * 50.0))},
      {"version", 1},
      {"writer", writer},
      {"hand_tilt_x_deg", hx_deg},
      {"hand_tilt_y_deg", hy_deg},
      {"ax_m_s2", 0.0},
      {"ay_m_s2", 0.0},
      {"az_m_s2", 9.81},
      {"gx_deg_s", 0.0},
      {"gy_deg_s", 0.0},
      {"gz_deg_s", 0.0},
      {"battery_pct", 90},
      {"rssi_dbm", -50},
      {"is_calibrated", calibrated},
      {"is_connected", connected},
      {"firmware_version", 1},
  };
  return {std::string(topics::kGloveState), std::move(msg), t_s};
}

ObservedMessage make_platform_sample(double t_s, double x_deg, double y_deg, const std::string& fault = "none",
                                     bool is_e_stop = false, const std::string& source = "glove",
                                     const std::string& mode = "glove", bool laptop_connected = true,
                                     bool glove_connected = true, const std::string& writer = "bridge") {
  Json msg = {
      {"timestamp_s", t_s},
      {"seq", static_cast<std::int64_t>(std::llround(t_s * 50.0))},
      {"version", 1},
      {"writer", writer},
      {"tilt_x_deg", x_deg},
      {"tilt_y_deg", y_deg},
      {"applied_tilt_x_deg", x_deg},
      {"applied_tilt_y_deg", y_deg},
      {"source", source},
      {"mode", mode},
      {"mode_button_presses", 0},
      {"is_e_stop", is_e_stop},
      {"is_laptop_connected", laptop_connected},
      {"is_glove_connected", glove_connected},
      {"fault", fault},
  };
  return {std::string(topics::kPlatformState), std::move(msg), t_s};
}

struct SimulatedRun {
  std::vector<GloveStepWindow> step_windows;
  std::vector<ObservedMessage> glove_samples;
  std::vector<ObservedMessage> platform_samples;
};

SimulatedRun simulate_hand_calculated_run(const GloveFixture& fixture, double glove_offset_s = 0.0,
                                          double max_speed_deg_s = 60.0) {
  constexpr double kDtS = 0.02;
  double cur_x = 0.0;
  double cur_y = 0.0;
  double t_now = 1000.0;
  SimulatedRun run;

  for (const GloveStep& step : fixture.steps) {
    const double t_start = t_now;
    const auto [goal_x, goal_y] = hand_calculated_targets().at(step.name);
    const int n_ticks = static_cast<int>(std::llround(step.hold_s / kDtS));
    for (int i = 0; i < n_ticks; ++i) {
      const double max_step = max_speed_deg_s * kDtS;
      cur_x += std::clamp(goal_x - cur_x, -max_step, max_step);
      cur_y += std::clamp(goal_y - cur_y, -max_step, max_step);
      run.glove_samples.push_back(
          make_glove_sample(t_now + glove_offset_s, step.hand_tilt_x_deg, step.hand_tilt_y_deg));
      run.platform_samples.push_back(make_platform_sample(t_now, cur_x, cur_y));
      t_now += kDtS;
    }
    run.step_windows.push_back(GloveStepWindow{step, t_start, t_now});
  }
  return run;
}

TEST(GloveChecks, CompliantRunAndTimingOffsetPass) {
  const GloveFixtureValidation validated = validate_a_t2_fixture(load_default_fixture());
  ASSERT_TRUE(validated.ok) << validated.detail;
  ASSERT_TRUE(validated.fixture.has_value());

  const AT2Params params{12.0, 1.0, 2.0, 3.0, 1.0};
  for (const double offset_s : {0.0, -0.02}) {
    const SimulatedRun run = simulate_hand_calculated_run(*validated.fixture, offset_s);
    const AT2SafetyErrors safety = check_a_t2_safety(run.glove_samples, run.platform_samples, 12.0);
    const std::vector<std::string> state_err =
        check_a_t2_state(run.glove_samples, run.platform_samples, run.step_windows.front().t_start_s);
    const std::vector<std::string> track_err =
        check_a_t2_tracking(run.step_windows, run.glove_samples, run.platform_samples, params);
    EXPECT_TRUE(safety.schema_errors.empty());
    EXPECT_TRUE(safety.fault_errors.empty());
    EXPECT_TRUE(safety.bound_errors.empty());
    EXPECT_TRUE(state_err.empty());
    EXPECT_TRUE(track_err.empty());
  }
}

TEST(GloveChecks, StationaryPlateAndDisconnectedGloveFail) {
  const GloveFixtureValidation validated = validate_a_t2_fixture(load_default_fixture());
  ASSERT_TRUE(validated.ok);
  const AT2Params params{12.0, 1.0, 2.0, 3.0, 1.0};
  const SimulatedRun run = simulate_hand_calculated_run(*validated.fixture);

  std::vector<ObservedMessage> zero_g;
  for (const ObservedMessage& sample : run.glove_samples) {
    zero_g.push_back(make_glove_sample(sample.t_recv_s, 0.0, 0.0));
  }
  std::vector<ObservedMessage> zero_p;
  for (const ObservedMessage& sample : run.platform_samples) {
    zero_p.push_back(make_platform_sample(sample.t_recv_s, 0.0, 0.0));
  }
  EXPECT_FALSE(check_a_t2_tracking(run.step_windows, zero_g, zero_p, params).empty());

  std::vector<ObservedMessage> bad_g = run.glove_samples;
  for (ObservedMessage& sample : bad_g) {
    sample.message["is_connected"] = false;
  }
  std::vector<ObservedMessage> bad_p = run.platform_samples;
  for (ObservedMessage& sample : bad_p) {
    sample.message["source"] = "none";
    sample.message["mode"] = "simple";
  }
  EXPECT_FALSE(check_a_t2_state(bad_g, run.platform_samples, run.step_windows.front().t_start_s).empty());
  EXPECT_FALSE(check_a_t2_state(run.glove_samples, bad_p, run.step_windows.front().t_start_s).empty());
}

TEST(GloveChecks, SafetyAndPostSettleViolationsDetected) {
  const GloveFixtureValidation validated = validate_a_t2_fixture(load_default_fixture());
  ASSERT_TRUE(validated.ok);
  const AT2Params params{12.0, 1.0, 2.0, 3.0, 1.0};
  const SimulatedRun run = simulate_hand_calculated_run(*validated.fixture);

  std::vector<ObservedMessage> drifted = run.platform_samples;
  const double t_start = run.step_windows[2].t_start_s;
  auto it = std::find_if(drifted.begin(), drifted.end(),
                         [t_start](const ObservedMessage& m) { return m.t_recv_s >= t_start + 1.02; });
  ASSERT_NE(it, drifted.end());
  it->message["tilt_x_deg"] = 3.0;
  EXPECT_FALSE(check_a_t2_tracking(run.step_windows, run.glove_samples, drifted, params).empty());

  std::vector<ObservedMessage> over_imu = run.platform_samples;
  over_imu[10].message["tilt_x_deg"] = 12.8;
  EXPECT_FALSE(check_a_t2_safety(run.glove_samples, over_imu, 12.0).bound_errors.empty());

  std::vector<ObservedMessage> estop = run.platform_samples;
  estop[5].message["is_e_stop"] = true;
  EXPECT_FALSE(check_a_t2_safety(run.glove_samples, estop, 12.0).fault_errors.empty());
}

TEST(GloveChecks, ExtractParamsAndReplayFiltering) {
  EXPECT_FALSE(extract_a_t2_params({}).has_value());

  const Json spec = {
      {"variables",
       {
           {{"name", "max_tilt_deg"}, {"value", 12.0}},
           {{"name", "glove_gain"}, {"value", 0.0}},
           {{"name", "glove_deadzone_deg"}, {"value", 1.5}},
       }},
  };
  const auto extracted = extract_a_t2_params({{topics::variables_spec("platform"), spec, 1.0}});
  ASSERT_TRUE(extracted.has_value());
  EXPECT_DOUBLE_EQ(extracted->max_tilt_deg, 12.0);
  EXPECT_DOUBLE_EQ(extracted->glove_gain, 0.0);
  EXPECT_DOUBLE_EQ(extracted->deadzone_deg, 1.5);

  const std::vector<ObservedMessage> mixed{
      make_glove_sample(10.0, 0.0, 0.0, true, true, "replay"),
      make_glove_sample(9.5, 0.0, 0.0, true, true, "bridge"),
      make_glove_sample(10.5, 0.0, 0.0, true, true, "bridge"),
  };
  const auto live = live_topic_samples(mixed, topics::kGloveState, 10.0);
  ASSERT_EQ(live.size(), 1U);
  EXPECT_DOUBLE_EQ(live.front().t_recv_s, 10.5);
}

TEST(GloveChecks, EvaluateProducesAllSevenChecks) {
  const GloveFixtureValidation validated = validate_a_t2_fixture(load_default_fixture());
  ASSERT_TRUE(validated.ok);
  const SimulatedRun run = simulate_hand_calculated_run(*validated.fixture);

  std::vector<ObservedMessage> observed;
  observed.push_back({topics::variables_spec("platform"),
                      {{"variables",
                        {{{"name", "max_tilt_deg"}, {"value", 12.0}},
                         {{"name", "glove_gain"}, {"value", 1.0}},
                         {{"name", "glove_deadzone_deg"}, {"value", 2.0}}}}},
                      999.0});
  observed.insert(observed.end(), run.glove_samples.begin(), run.glove_samples.end());
  observed.insert(observed.end(), run.platform_samples.begin(), run.platform_samples.end());

  const std::vector<CheckResult> results = evaluate_a_t2(*validated.fixture, observed, run.step_windows, {});
  ASSERT_EQ(results.size(), 7U);
  for (const CheckResult& result : results) {
    EXPECT_TRUE(result.ok) << result.name << ": " << result.detail;
  }
}

}  // namespace
}  // namespace ondos::tilting_platform::requirement_tests
