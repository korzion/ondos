// Comparison test (CONTRIBUTING, C++ port): the C++ ObservationBuilder and to_target_tilt_deg get the same inputs
// as the Python ones did and must give the same outputs (tests/golden/observation/README.md).
#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <string>
#include <vector>

#include "ondos/auto_controller/action_scaling.h"
#include "ondos/auto_controller/observation_builder.h"
#include "ondos/json.h"
#include "pid_test_inputs.h"

namespace ondos::auto_controller {
namespace {

// Counts given in tests/golden/observation/README.md: a golden file with fewer cases must not pass.
constexpr std::size_t kGoldenObservationCaseCount = 124;
constexpr std::size_t kGoldenActionCaseCount = 60;

Json load_golden() {
  std::ifstream file(std::string(ONDOS_OBSERVATION_GOLDEN_DIR) + "/python_observation_golden.json");
  return Json::parse(file);
}

msg::PlatformState tilt_from(const Json& tilt) {
  msg::PlatformState state;
  state.tilt_x_deg = tilt.at("tilt_x_deg").get<double>();
  state.tilt_y_deg = tilt.at("tilt_y_deg").get<double>();
  return state;
}

std::vector<BoardPoint> points_from(const Json& points) {
  std::vector<BoardPoint> result;
  for (const Json& point : points) {
    result.push_back(point_from(point));
  }
  return result;
}

float expected(const Json& expected_observation, const char* key) {
  return static_cast<float>(expected_observation.at(key).get<double>());
}

void expect_same_observation(const Observation& got, const Json& want) {
  EXPECT_EQ(got.vx_mm_s, expected(want, "vx_mm_s"));
  EXPECT_EQ(got.vy_mm_s, expected(want, "vy_mm_s"));
  EXPECT_EQ(got.tilt_x_deg, expected(want, "tilt_x_deg"));
  EXPECT_EQ(got.tilt_y_deg, expected(want, "tilt_y_deg"));
  EXPECT_EQ(got.target_tilt_x_deg, expected(want, "target_tilt_x_deg"));
  EXPECT_EQ(got.target_tilt_y_deg, expected(want, "target_tilt_y_deg"));
  const Json& points = want.at("target_points_mm");
  ASSERT_EQ(points.size(), kRoutePointCount);
  for (std::size_t i = 0; i < kRoutePointCount; ++i) {
    EXPECT_EQ(got.target_points_mm[i][0], static_cast<float>(points.at(i).at(0).get<double>())) << "point " << i;
    EXPECT_EQ(got.target_points_mm[i][1], static_cast<float>(points.at(i).at(1).get<double>())) << "point " << i;
  }
}

TEST(ObservationComparison, SameObservationsAsPython) {
  const Json golden = load_golden();
  ASSERT_EQ(golden.at("observation_cases").size(), kGoldenObservationCaseCount);
  for (const Json& golden_case : golden.at("observation_cases")) {
    SCOPED_TRACE(golden_case.at("name").get<std::string>());
    const ObservationBuilder builder(ObservationScales::from_json(golden_case.at("scales")));
    const Json& previous = golden_case.at("previous_action");
    const Observation observation =
        builder.build(ball_from(golden_case.at("ball")), tilt_from(golden_case.at("tilt")),
                      TargetTiltDeg{previous.at(0).get<double>(), previous.at(1).get<double>()},
                      points_from(golden_case.at("targets")));
    expect_same_observation(observation, golden_case.at("observation"));
  }
}

TEST(ObservationComparison, SameTargetTiltsAsPython) {
  const Json golden = load_golden();
  ASSERT_EQ(golden.at("action_cases").size(), kGoldenActionCaseCount);
  for (std::size_t i = 0; i < kGoldenActionCaseCount; ++i) {
    SCOPED_TRACE("action case " + std::to_string(i + 1));
    const Json& golden_case = golden.at("action_cases").at(i);
    const Json& action = golden_case.at("action");
    const TargetTiltDeg got =
        to_target_tilt_deg(NormalizedAction{action.at(0).get<double>(), action.at(1).get<double>()},
                           golden_case.at("max_tilt_deg").get<double>(), golden_case.at("tilt_scale_pct").get<double>());
    EXPECT_DOUBLE_EQ(got.target_tilt_x_deg, golden_case.at("target_tilt_deg").at(0).get<double>());
    EXPECT_DOUBLE_EQ(got.target_tilt_y_deg, golden_case.at("target_tilt_deg").at(1).get<double>());
  }
}

}  // namespace
}  // namespace ondos::auto_controller
