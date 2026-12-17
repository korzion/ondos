// Comparison test (CONTRIBUTING, C++ port): the C++ PIDController and OutputShaper get the same
// inputs as the Python classes did and must give the same outputs (tests/golden/pid/README.md).
#include <gtest/gtest.h>

#include <cstddef>
#include <fstream>
#include <optional>
#include <string>

#include "ondos/auto_controller/output_shaper.h"
#include "ondos/auto_controller/pid_controller.h"
#include "ondos/json.h"
#include "pid_test_inputs.h"

namespace ondos::auto_controller {
namespace {

// Counts given in tests/golden/pid/README.md: a golden file with fewer cases must not pass.
constexpr std::size_t kGoldenPidSequenceCount = 9;
constexpr std::size_t kGoldenShaperCaseCount = 2;

Json load_golden() {
  std::ifstream file(std::string(ONDOS_PID_GOLDEN_DIR) + "/python_pid_golden.json");
  return Json::parse(file);
}

std::optional<double> optional_number(const Json& value) {
  if (value.is_null()) {
    return std::nullopt;
  }
  return value.get<double>();
}

TargetTiltDeg tilt_from(const Json& pair) { return TargetTiltDeg{pair.at(0).get<double>(), pair.at(1).get<double>()}; }

// Returns the output of one step; empty for a step that only changes the controller.
std::optional<TargetTiltDeg> run_pid_step(PIDController& controller, const Json& step) {
  if (step.contains("reset")) {
    controller.reset();
    return std::nullopt;
  }
  if (step.contains("gains")) {
    controller.set_gains(gains_from(step.at("gains")));
    return std::nullopt;
  }
  if (step.contains("max_tilt_deg")) {
    controller.set_max_tilt_deg(step.at("max_tilt_deg").get<double>());
    return std::nullopt;
  }
  return controller.compute(ball_from(step.at("ball")), point_from(step.at("target_mm")),
                            optional_number(step.at("dt_s")));
}

std::optional<TargetTiltDeg> run_shaper_step(OutputShaper& shaper, const Json& step) {
  if (step.contains("reset")) {
    shaper.reset();
    return std::nullopt;
  }
  const Json& limits_json = step.at("limits");
  OutputLimits limits;
  limits.max_tilt_deg = limits_json.at("max_tilt_deg").get<double>();
  if (limits_json.contains("action_smoothing_pct")) {
    limits.action_smoothing_pct = limits_json.at("action_smoothing_pct").get<double>();
  }
  return shaper.shape(tilt_from(step.at("action")), limits);
}

void expect_same_output(const std::optional<TargetTiltDeg>& got, const Json& expected, const std::string& where) {
  SCOPED_TRACE(where);
  ASSERT_EQ(got.has_value(), !expected.is_null());
  if (!got) {
    return;
  }
  EXPECT_DOUBLE_EQ(got->target_tilt_x_deg, expected.at(0).get<double>());
  EXPECT_DOUBLE_EQ(got->target_tilt_y_deg, expected.at(1).get<double>());
}

TEST(PidComparison, SameOutputsAsPython) {
  const Json golden = load_golden();
  ASSERT_EQ(golden.at("pid_sequences").size(), kGoldenPidSequenceCount);
  for (const Json& sequence : golden.at("pid_sequences")) {
    const Json& settings = sequence.at("settings");
    PIDController controller(gains_from(settings), settings.at("max_tilt_deg").get<double>());
    const Json& steps = sequence.at("steps");
    const Json& outputs = sequence.at("outputs");
    ASSERT_EQ(steps.size(), outputs.size());
    for (std::size_t i = 0; i < steps.size(); ++i) {
      const std::string where = sequence.at("name").get<std::string>() + " step " + std::to_string(i + 1);
      expect_same_output(run_pid_step(controller, steps.at(i)), outputs.at(i), where);
    }
  }
}

TEST(OutputShaperComparison, SameOutputsAsPython) {
  const Json golden = load_golden();
  ASSERT_EQ(golden.at("shaper_cases").size(), kGoldenShaperCaseCount);
  for (const Json& shaper_case : golden.at("shaper_cases")) {
    OutputShaper shaper;
    const Json& steps = shaper_case.at("steps");
    const Json& outputs = shaper_case.at("outputs");
    ASSERT_EQ(steps.size(), outputs.size());
    for (std::size_t i = 0; i < steps.size(); ++i) {
      const std::string where = shaper_case.at("name").get<std::string>() + " step " + std::to_string(i + 1);
      expect_same_output(run_shaper_step(shaper, steps.at(i)), outputs.at(i), where);
    }
  }
}

}  // namespace
}  // namespace ondos::auto_controller
