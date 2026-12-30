// Pure checks and fixture validation for A-T2 Glove control (A-R2), matching tilting-platform/run_test.py (#293).
// Plain functions without a bus, so unit tests and comparison tests run them offline.
#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "check_result.h"
#include "ondos/json.h"
#include "ondos/test_suite.h"

namespace ondos::tilting_platform::requirement_tests {

inline constexpr double kAT2ObserveTailS = 1.0;
inline constexpr std::string_view kAT2GameId = "20261204-140500";
inline constexpr double kAT2GameStateRateHz = 10.0;
inline constexpr double kAT2AngleEpsDeg = 0.05;
inline constexpr double kAT2ImuBoundTolDeg = 0.5;
inline constexpr double kAT2HandMatchTolDeg = 0.5;
inline constexpr double kAT2BoundaryMarginS = 0.05;
inline constexpr double kAT2StartupGraceS = 0.5;
inline constexpr double kAT2CleanupWaitS = 0.25;

struct AT2Params {
  double max_tilt_deg = 0.0;
  double glove_gain = 0.0;
  double deadzone_deg = 0.0;
  double tolerance_deg = 0.0;
  double settle_timeout_s = 0.0;
};

struct GloveStep {
  std::string name;
  double hand_tilt_x_deg = 0.0;
  double hand_tilt_y_deg = 0.0;
  double hold_s = 0.0;
};

struct GloveFixture {
  std::string maze_id;
  std::string mode;
  double tolerance_deg = 0.0;
  double settle_timeout_s = 0.0;
  double sample_rate_hz = 0.0;
  std::vector<GloveStep> steps;
};

struct GloveFixtureValidation {
  bool ok = false;
  std::string detail;
  std::optional<GloveFixture> fixture;
};

struct GloveStepWindow {
  GloveStep step;
  double t_start_s = 0.0;
  double t_end_s = 0.0;
};

struct GloveVariables {
  double max_tilt_deg = 0.0;
  double glove_gain = 0.0;
  double deadzone_deg = 0.0;
};

struct AT2SafetyErrors {
  std::vector<std::string> schema_errors;
  std::vector<std::string> fault_errors;
  std::vector<std::string> bound_errors;
};

// Firmware mapping: sign(hand) * max(0, |hand| - deadzone) * gain, clamped to +/-max_tilt_deg.
double expected_a_t2_tilt(double hand_deg, double gain, double deadzone_deg, double max_tilt_deg);

// Validates glove_data.json (maze_id, mode == "glove", positive rates/tolerances, non-empty steps with hold_s margin).
GloveFixtureValidation validate_a_t2_fixture(const Json& cfg);

// Extracts max_tilt_deg (> 0), glove_gain (>= 0) and glove_deadzone_deg (>= 0) from platform/variables_spec.
std::optional<GloveVariables> extract_a_t2_params(const std::vector<ObservedMessage>& observed);

// Filters observed messages to one topic, skipping non-objects, writer == "replay", and samples before min_t_s.
std::vector<ObservedMessage> live_topic_samples(const std::vector<ObservedMessage>& observed,
                                                std::string_view topic_name, std::optional<double> min_t_s);

// Checks IF-02 schema validity on glove/state and platform/state, zero e_stop/fault, and tilt bounds.
AT2SafetyErrors check_a_t2_safety(const std::vector<ObservedMessage>& glove_samples,
                                  const std::vector<ObservedMessage>& platform_samples, double max_tilt_deg);

// Checks connection, calibration, source == "glove" and mode == "glove" after the startup grace period.
std::vector<std::string> check_a_t2_state(const std::vector<ObservedMessage>& glove_samples,
                                          const std::vector<ObservedMessage>& platform_samples, double start_t_s);

// Checks per-step glove/state fidelity and post-settle platform/state IMU tracking against expected_a_t2_tilt.
std::vector<std::string> check_a_t2_tracking(const std::vector<GloveStepWindow>& step_windows,
                                             const std::vector<ObservedMessage>& glove_samples,
                                             const std::vector<ObservedMessage>& platform_samples,
                                             const AT2Params& params);

// Evaluates all A-T2 checks after fixture validation (received samples, variables_spec, schema, state, fault, bounds,
// tracking) and returns them in the order reported by TestContext::check().
std::vector<CheckResult> evaluate_a_t2(const GloveFixture& fixture, const std::vector<ObservedMessage>& observed,
                                       const std::vector<GloveStepWindow>& step_windows,
                                       const std::vector<std::string>& stream_errors);

}  // namespace ondos::tilting_platform::requirement_tests
