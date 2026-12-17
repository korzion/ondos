// run_test of D · Auto Controller (CONTRIBUTING rule 7): `run_test <TEST-ID>`.
// The other D tests are still in run_test.py until they are ported (#314, #320).
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

#include "ondos/auto_controller/pid_controller.h"
#include "ondos/generated/topics.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"
#include "pid_test_inputs.h"

namespace {

using ondos::Json;
using ondos::TestContext;
using ondos::auto_controller::ball_from;
using ondos::auto_controller::gains_from;
using ondos::auto_controller::PIDController;
using ondos::auto_controller::point_from;
using ondos::auto_controller::TargetTiltDeg;

// ---------------------------------------------------------------- D-T5

constexpr double kMsPerS = 1000.0;
constexpr double kReferenceMaxStepS = ondos::constants::kControllerInputMaxAgeMs / kMsPerS;
constexpr int kFixedDecimals = 6;
constexpr std::size_t kNumberTextSize = 64;

// One output per step; empty for a reset step.
using Outputs = std::vector<std::optional<TargetTiltDeg>>;

// Settings of one sequence: the fixture's, with the sequence's own overrides.
Json sequence_settings(const Json& fixture, const Json& sequence) {
  Json settings = fixture.at("settings");
  if (sequence.contains("settings")) {
    settings.update(sequence.at("settings"));
  }
  return settings;
}

bool is_reset(const Json& step) { return step.value("reset", false); }

// A number as Python prints it (shortest form that reads back the same, with ".0" for whole numbers).
std::string python_number(double value) {
  char buffer[kNumberTextSize];
  const auto result = std::to_chars(buffer, buffer + sizeof(buffer), value);
  std::string text(buffer, result.ptr);
  if (std::isfinite(value) && text.find_first_of(".e") == std::string::npos) {
    text += ".0";
  }
  return text;
}

std::string python_tuple(const TargetTiltDeg& tilt) {
  return "(" + python_number(tilt.target_tilt_x_deg) + ", " + python_number(tilt.target_tilt_y_deg) + ")";
}

std::string python_list(const Json& pair) {
  return "[" + python_number(pair.at(0).get<double>()) + ", " + python_number(pair.at(1).get<double>()) + "]";
}

std::string fixed(double value) {
  char buffer[kNumberTextSize];
  std::snprintf(buffer, sizeof(buffer), "%.*f", kFixedDecimals, value);
  return buffer;
}

// One axis of the D.5 formula, written out independently of PIDController.
double reference_axis(const Json& settings, double error_mm, double velocity_mm_s, double dt_s, double& integral_deg) {
  const double max_tilt = settings.at("max_tilt_deg").get<double>();
  const double integral_limit = settings.at("pid_integral_limit_deg").get<double>();
  const double p_term = settings.at("pid_kp_deg_per_mm").get<double>() * error_mm;
  const double d_term = -settings.at("pid_kd_deg_per_mm_s").get<double>() * velocity_mm_s;
  const double new_integral = std::max(
      -integral_limit,
      std::min(integral_limit, integral_deg + settings.at("pid_ki_deg_per_mm_per_s").get<double>() * error_mm * dt_s));
  const double unclamped = p_term + new_integral + d_term;
  const bool saturated = unclamped > max_tilt || unclamped < -max_tilt;
  const bool pushes_further = (new_integral - integral_deg) * unclamped > 0.0;
  if (!(saturated && pushes_further)) {
    integral_deg = new_integral;
  }
  return std::max(-max_tilt, std::min(max_tilt, p_term + integral_deg + d_term));
}

// The D.5 formula step by step: the test computes the expected result itself.
Outputs reference_pid_outputs(const Json& steps, const Json& settings) {
  double integral_x_deg = 0.0;
  double integral_y_deg = 0.0;
  std::optional<double> previous_time_s;
  Outputs outputs;
  for (const Json& step : steps) {
    if (is_reset(step)) {
      integral_x_deg = integral_y_deg = 0.0;
      previous_time_s.reset();
      outputs.emplace_back();
      continue;
    }
    const Json& ball = step.at("ball");
    const Json& target = step.at("target_points_mm").at(0);
    const double time_s = ball.at("timestamp_s").get<double>();
    double dt_s = 0.0;
    if (previous_time_s && time_s > *previous_time_s) {
      dt_s = std::min(time_s - *previous_time_s, kReferenceMaxStepS);
    }
    previous_time_s = time_s;
    TargetTiltDeg tilt;
    tilt.target_tilt_x_deg = reference_axis(settings, target.at(0).get<double>() - ball.at("x_mm").get<double>(),
                                            ball.at("vx_mm_s").get<double>(), dt_s, integral_x_deg);
    tilt.target_tilt_y_deg = reference_axis(settings, target.at(1).get<double>() - ball.at("y_mm").get<double>(),
                                            ball.at("vy_mm_s").get<double>(), dt_s, integral_y_deg);
    outputs.emplace_back(tilt);
  }
  return outputs;
}

// Feeds the steps to PIDController as AutoControllerApp does: dt from consecutive timestamp_s.
Outputs run_pid_controller(const Json& steps, const Json& settings) {
  PIDController controller(gains_from(settings), settings.at("max_tilt_deg").get<double>());
  std::optional<double> previous_time_s;
  Outputs outputs;
  for (const Json& step : steps) {
    if (is_reset(step)) {
      controller.reset();
      previous_time_s.reset();
      outputs.emplace_back();
      continue;
    }
    const Json& ball = step.at("ball");
    const Json& target = step.at("target_points_mm").at(0);
    const double time_s = ball.at("timestamp_s").get<double>();
    std::optional<double> dt_s;
    if (previous_time_s) {
      dt_s = time_s - *previous_time_s;
    }
    previous_time_s = time_s;
    outputs.emplace_back(controller.compute(ball_from(ball), point_from(target), dt_s));
  }
  return outputs;
}

bool is_close(const TargetTiltDeg& got, double expected_x_deg, double expected_y_deg, double tolerance_deg) {
  return std::abs(got.target_tilt_x_deg - expected_x_deg) <= tolerance_deg &&
         std::abs(got.target_tilt_y_deg - expected_y_deg) <= tolerance_deg;
}

void check_matches_formula(TestContext& t, const std::string& name, const Outputs& got, const Outputs& reference,
                           double tolerance_deg) {
  int ball_step_count = 0;
  std::optional<std::size_t> first_mismatch;
  for (std::size_t i = 0; i < got.size(); ++i) {
    if (!got[i]) {
      continue;
    }
    ++ball_step_count;
    const TargetTiltDeg& expected = *reference[i];
    if (!first_mismatch && !is_close(*got[i], expected.target_tilt_x_deg, expected.target_tilt_y_deg, tolerance_deg)) {
      first_mismatch = i;
    }
  }
  const std::string detail = first_mismatch ? "step " + std::to_string(*first_mismatch + 1) + ": got " +
                                                  python_tuple(*got[*first_mismatch]) + ", reference " +
                                                  python_tuple(*reference[*first_mismatch])
                                            : std::to_string(ball_step_count) + " steps";
  t.check(name + ": outputs match the D.5 formula", !first_mismatch, detail);
}

void check_within_bounds(TestContext& t, const std::string& name, const Outputs& got, double max_tilt_deg) {
  std::optional<std::size_t> first_out_of_bounds;
  for (std::size_t i = 0; i < got.size() && !first_out_of_bounds; ++i) {
    if (got[i] && (std::abs(got[i]->target_tilt_x_deg) > max_tilt_deg ||
                   std::abs(got[i]->target_tilt_y_deg) > max_tilt_deg)) {
      first_out_of_bounds = i;
    }
  }
  const std::string detail = first_out_of_bounds ? "step " + std::to_string(*first_out_of_bounds + 1) + ": " +
                                                       python_tuple(*got[*first_out_of_bounds])
                                                 : "";
  t.check(name + ": outputs within +/-" + python_number(max_tilt_deg) + " deg", !first_out_of_bounds, detail);
}

void check_hand_calculated(TestContext& t, const std::string& name, const Json& steps, const Outputs& got,
                           double tolerance_deg) {
  for (std::size_t i = 0; i < steps.size(); ++i) {
    const Json& step = steps.at(i);
    if (!step.contains("expected_tilt_deg")) {
      continue;
    }
    const Json& expected = step.at("expected_tilt_deg");
    const std::string label = name + " step " + std::to_string(i + 1) + ": " + step.value("note", "fixed value");
    if (!got[i]) {
      t.check(label, false, "a reset step has no output to compare");
      continue;
    }
    t.check(label, is_close(*got[i], expected.at(0).get<double>(), expected.at(1).get<double>(), tolerance_deg),
            "got (" + fixed(got[i]->target_tilt_x_deg) + ", " + fixed(got[i]->target_tilt_y_deg) + "), expected " +
                python_list(expected));
  }
}

void d_t5(TestContext& t) {
  const Json fixture = t.load_json("sequences.json");
  const double tolerance_deg = fixture.at("tolerance_deg").get<double>();
  for (const Json& sequence : fixture.at("sequences")) {
    const std::string name = sequence.at("name").get<std::string>();
    const Json settings = sequence_settings(fixture, sequence);
    const Json& steps = sequence.at("steps");
    const Outputs got = run_pid_controller(steps, settings);
    const Outputs reference = reference_pid_outputs(steps, settings);

    check_matches_formula(t, name, got, reference, tolerance_deg);
    check_within_bounds(t, name, got, settings.at("max_tilt_deg").get<double>());
    check_hand_calculated(t, name, steps, got, tolerance_deg);
  }
}

}  // namespace

int main(int argc, char** argv) {
  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("D-T5", "PID output", "D-R5", d_t5);
  return suite.main(argc, argv);
}
