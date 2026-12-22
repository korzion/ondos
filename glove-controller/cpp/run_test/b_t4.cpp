// B-T4 Calibration and signs (B-R3): the held positions read 0 ± 1° after calibrate, each tilt moves its own axis with
// the right sign, and position B reads away from the first zero (fixtures/B-T4/README.md).
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <string>
#include <string_view>

#include "b_tests.h"
#include "ondos/glove_controller/bt4_analysis.h"
#include "ondos/glove_controller/number_text.h"
#include "ondos/glove_controller/session_log.h"

namespace ondos::glove_controller::requirement_tests {
namespace {

constexpr std::size_t kCalibrateCommands = 2;  // calibrate before hold_a and before hold_b

std::string axis_name(bt4::Axis axis) { return axis == bt4::Axis::kX ? "x" : "y"; }

std::string degrees(double value) { return fixed_text(value, 2, true) + "°"; }

std::string both_axes(const bt4::PhaseReading& reading) {
  return "x " + degrees(reading.mean_x_deg) + ", y " + degrees(reading.mean_y_deg);
}

const bt4::TiltPhaseSpec* tilt_phase(std::string_view phase) {
  const auto found = std::find_if(bt4::kTiltPhases.begin(), bt4::kTiltPhases.end(),
                                  [phase](const bt4::TiltPhaseSpec& spec) { return spec.phase == phase; });
  return found == bt4::kTiltPhases.end() ? nullptr : &*found;
}

void check_held(TestContext& t, const std::string& phase, const bt4::PhaseReading& reading) {
  const double limit = bt4::kHeldLimitDeg;
  t.check(phase + ": the held position reads 0 ± " + fixed_text(limit, 0) + "°",
          std::abs(reading.mean_x_deg) <= limit && std::abs(reading.mean_y_deg) <= limit, both_axes(reading));
  t.check(phase + ": is_calibrated is 1", reading.is_calibrated_always);
}

void check_tilt(TestContext& t, const std::string& phase, const bt4::PhaseReading& reading,
                const bt4::TiltPhaseSpec& spec) {
  const bt4::Axis other_axis = spec.axis == bt4::Axis::kX ? bt4::Axis::kY : bt4::Axis::kX;
  const double change = spec.sign * bt4::tilt_change_deg(reading, spec.axis);
  const double cross = std::abs(bt4::tilt_change_deg(reading, other_axis));
  t.check(phase + ": " + axis_name(spec.axis) + " goes " + (spec.sign > 0 ? "positive" : "negative") +
              " by at least " + fixed_text(bt4::kMinTiltDeg, 0) + "°",
          change >= bt4::kMinTiltDeg, axis_name(spec.axis) + " " + degrees(spec.sign * change));
  t.check(phase + ": the other axis (" + axis_name(other_axis) + ") changes less", cross < change,
          axis_name(other_axis) + " " + degrees(bt4::tilt_change_deg(reading, other_axis)));
}

}  // namespace

void b_t4(TestContext& t) {
  const bt4::Bt4Result result = bt4::analyse(parse_log(read_text(t.path("capture.log"))));
  t.check("no error lines in the logs", result.errors.empty(), join_sorted_unique(result.errors));
  t.check("the receiver raised calibrate twice (ok,calibrate)", result.calibrate_ack_count >= kCalibrateCommands,
          std::to_string(result.calibrate_ack_count) + " ok lines");
  const auto played = static_cast<std::size_t>(
      std::count(result.calibrate_motor_on.begin(), result.calibrate_motor_on.end(), true));
  t.check("the glove played the Calibrated pattern (motor_on,4) after each calibrate",
          result.calibrate_motor_on.size() >= kCalibrateCommands && played == result.calibrate_motor_on.size(),
          std::to_string(played) + " of " + std::to_string(result.calibrate_motor_on.size()) + " calibrate commands");
  for (const std::string_view phase_name : bt4::kPhases) {
    const std::string phase(phase_name);
    const auto found = result.readings.find(phase);
    const std::size_t samples = found == result.readings.end() ? 0 : found->second.sample_count;
    if (!t.check(phase + ": at least " + std::to_string(bt4::kMinSamples) + " GloveData samples",
                 samples >= bt4::kMinSamples, std::to_string(samples) + " samples")) {
      continue;
    }
    const bt4::PhaseReading& reading = found->second;
    if (phase_name == bt4::kPhaseHoldA || phase_name == bt4::kPhaseHoldB) {
      check_held(t, phase, reading);
    } else if (const bt4::TiltPhaseSpec* spec = tilt_phase(phase_name)) {
      check_tilt(t, phase, reading, *spec);
    } else {
      t.check(phase + ": position B reads at least " + fixed_text(bt4::kMinPositionBDifferenceDeg, 0) +
                  "° away from the first zero",
              bt4::position_b_difference_deg(reading) >= bt4::kMinPositionBDifferenceDeg, both_axes(reading));
    }
  }
}

}  // namespace ondos::glove_controller::requirement_tests
