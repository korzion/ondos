// B-T2 Vibration patterns (B-R2): every case of haptic_cases.csv reaches the glove once, and the motor starts within
// 100 ms of the Haptic, or stays off when the case expects no motor (fixtures/B-T2/README.md).
#include <stdexcept>
#include <string>
#include <vector>

#include "b_tests.h"
#include "ondos/glove_controller/bt2_analysis.h"
#include "ondos/glove_controller/number_text.h"
#include "ondos/glove_controller/session_log.h"

namespace ondos::glove_controller::requirement_tests {
namespace {

constexpr double kMaxDelayMs = 100.0;  // B-R2: from the arrival of a Haptic to the motor-on

std::string case_name(const bt2::CaseResult& result) {
  const bt2::HapticCase& haptic = result.haptic_case;
  return "case " + std::to_string(result.index) + ": pattern " + std::to_string(haptic.pattern_id) + ", " +
         std::to_string(haptic.intensity_pct) + " %, " + std::to_string(haptic.duration_ms) + " ms, vibration " +
         (haptic.is_vibration_enabled ? "on" : "off");
}

}  // namespace

void b_t2(TestContext& t) {
  std::vector<bt2::HapticCase> cases;
  try {
    cases = bt2::parse_cases(read_text(t.path("haptic_cases.csv")));
  } catch (const std::invalid_argument& error) {
    t.check("haptic_cases.csv is valid", false, error.what());
    return;
  }
  t.check("haptic_cases.csv has cases", !cases.empty(), std::to_string(cases.size()) + " cases");
  const std::vector<LogEntry> entries = parse_log(read_text(t.path("capture.log")));
  for (const bt2::CaseResult& result : bt2::analyse(cases, entries)) {
    const std::string name = case_name(result);
    t.check(name + ": the glove got the packet (haptic_rx)", result.haptic_rx_count == 1,
            std::to_string(result.haptic_rx_count) + " haptic_rx lines");
    if (!result.error_lines.empty()) {
      t.check(name + ": no error lines", false, join(result.error_lines));
    }
    if (result.haptic_case.expects_motor()) {
      t.check(name + ": motor on within " + fixed_text(kMaxDelayMs, 0) + " ms",
              result.delay_ms && *result.delay_ms <= kMaxDelayMs,
              result.delay_ms ? fixed_text(*result.delay_ms, 2) + " ms" : "no motor_on");
    } else {
      t.check(name + ": the motor stays off", result.motor_on_count == 0,
              std::to_string(result.motor_on_count) + " motor_on lines");
    }
  }
}

}  // namespace ondos::glove_controller::requirement_tests
