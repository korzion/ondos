// The cases of E-T4 (fixtures/E-T4/, see its README) and the rules for the E-stop warning. No bus and no window here,
// so the unit tests cover it.
#pragma once

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "ondos/recording.h"
#include "ondos/test_suite.h"
#include "run_test/check_result.h"
#include "run_test/ui_log_reader.h"

namespace ondos::control_station::requirement_tests {

// How the platform answers one press of E-STOP.
struct EStopCase {
  std::optional<double> answer_after_ms;       // when it confirms, after the click; no value: never
  msg::Writer writer = msg::Writer::kBridge;  // kReplay: a replayed confirmation, which must not count
};

// When the warning must appear, from params.json.
struct WarningLimits {
  double confirm_timeout_ms = 0.0;
  double early_tolerance_ms = 0.0;
  double late_tolerance_ms = 0.0;
  double watch_s = 0.0;
};

struct EStopInputs {
  std::vector<EStopCase> cases;
  Json platform_state;  // the fields of platform/state
  double rate_hz = 0.0;
};

// Throws std::exception (what is wrong, for the person who edited the files) if the files cannot be used.
EStopInputs load_e_stop_inputs(const TestContext& t);

// Cases and limits that would give no result or a random one, named before anyone is asked to press.
std::vector<std::string> case_problems(const EStopInputs& inputs, const WarningLimits& limits);

// Both platform/state messages the test sends, without and with the E-stop, for the schema check.
std::vector<FixtureLine> platform_messages(const Json& platform_state);

// "case 3 (answer at 1500 ms)", for the PASS/FAIL lines.
std::string case_name(std::size_t number, const EStopCase& e_stop_case);

// E-R2 for one press: the warning comes after confirm_timeout_ms and stays, unless a live confirmation comes first; a
// late one clears it. answered_s is when the test confirmed (its own clock); changes are the app's changes of the
// warning from the click to the end of the watch.
std::vector<CheckResult> check_warning(const EStopCase& e_stop_case, double click_s, std::optional<double> answered_s,
                                       const std::vector<BannerChange>& changes, const WarningLimits& limits);

}  // namespace ondos::control_station::requirement_tests
