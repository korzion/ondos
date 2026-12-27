#include "run_test/e_t4_cases.h"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "fixtures/timer_period.h"
#include "ondos/generated/topics.h"
#include "run_test/command_timing.h"
#include "run_test/test_inputs.h"

namespace ondos::control_station::requirement_tests {
namespace {

constexpr char kCasesFile[] = "cases.json";
constexpr char kPlatformStateFile[] = "platform_state.json";
constexpr char kIsEStopField[] = "is_e_stop";

EStopCase read_case(const Json& entry) {
  EStopCase e_stop_case;
  const Json& answer = entry.at("answer_after_ms");
  if (!answer.is_null()) {
    e_stop_case.answer_after_ms = answer.get<double>();
  }
  const auto writer = entry.value("writer", std::string(msg::to_string(msg::Writer::kBridge)));
  const bool is_known = msg::from_string(writer, e_stop_case.writer);
  if (!is_known || (e_stop_case.writer != msg::Writer::kBridge && e_stop_case.writer != msg::Writer::kReplay)) {
    throw std::runtime_error(std::string(kCasesFile) + ": " + entry.dump() + ": writer must be bridge or replay");
  }
  return e_stop_case;
}

// Whole ms, as the limits are given: the subtraction of two clock times must not turn an exact 1000 ms into 999.9999.
double whole_ms(double from_s, double to_s) { return std::round((to_s - from_s) * kMsPerS); }

std::string ms_text(double value) { return short_text(value) + " ms"; }

bool is_live(const EStopCase& e_stop_case) { return e_stop_case.writer == msg::Writer::kBridge; }

const BannerChange* first_change(const std::vector<BannerChange>& changes, bool is_on, double from_s) {
  const auto found = std::find_if(changes.begin(), changes.end(), [&](const BannerChange& change) {
    return change.is_on == is_on && change.t_s >= from_s;
  });
  return found == changes.end() ? nullptr : &*found;
}

// Once on, the warning stays on until the live confirmation, or to the end of the watch if none comes: a replayed
// confirmation must not clear it either. cleared_from_s is the earliest time a live confirmation can clear it.
CheckResult check_stays_on(const BannerChange& on, const BannerChange* off, double click_s,
                           std::optional<double> cleared_from_s) {
  const bool is_early = off != nullptr && off->t_s > on.t_s && (!cleared_from_s || off->t_s < *cleared_from_s);
  return {std::string("warning stays on until ") + (cleared_from_s ? "the live confirmation" : "the end of the watch"),
          !is_early, is_early ? "off at " + ms_text(whole_ms(click_s, off->t_s)) : ""};
}

CheckResult check_cleared(const std::vector<BannerChange>& changes, double answered_s, double cleared_from_s,
                          double late_tolerance_ms) {
  const BannerChange* off = first_change(changes, false, cleared_from_s);
  const std::string name = "warning cleared by the late confirmation";
  if (off == nullptr) {
    return {name, false, "still on"};
  }
  const double off_ms = whole_ms(answered_s, off->t_s);
  return {name, off_ms <= late_tolerance_ms, ms_text(off_ms) + " after it"};
}

}  // namespace

EStopInputs load_e_stop_inputs(const TestContext& t) {
  EStopInputs inputs;
  const Json cases = t.load_json(kCasesFile);
  for (const Json& entry : cases.at("cases")) {
    inputs.cases.push_back(read_case(entry));
  }
  if (inputs.cases.empty()) {
    throw std::runtime_error(std::string(kCasesFile) + ": no cases");
  }
  const Json platform_state = t.load_json(kPlatformStateFile);
  inputs.platform_state = platform_state.at("msg");
  inputs.rate_hz = platform_state.at("rate_hz").get<double>();
  period_from_rate(inputs.rate_hz, kPlatformStateFile);  // throws if the rate cannot be used
  return inputs;
}

std::vector<std::string> case_problems(const EStopInputs& inputs, const WarningLimits& limits) {
  std::vector<std::string> problems;
  // A confirmation goes out with the next platform/state, up to one period after answer_after_ms, so a live answer this
  // close to confirm_timeout_ms may come before or after the app's timer: the result would be random.
  const double unclear_ms = kMsPerS / inputs.rate_hz;
  for (std::size_t i = 0; i < inputs.cases.size(); ++i) {
    const EStopCase& e_stop_case = inputs.cases[i];
    if (!e_stop_case.answer_after_ms) {
      continue;
    }
    const double answer_ms = *e_stop_case.answer_after_ms;
    const std::string name = "case " + std::to_string(i + 1) + ": answer_after_ms " + short_text(answer_ms);
    if (answer_ms < 0.0 || answer_ms >= limits.watch_s * kMsPerS) {
      problems.push_back(name + " is not inside watch_s, " + short_text(limits.watch_s) + " s");
    } else if (is_live(e_stop_case) && std::abs(answer_ms - limits.confirm_timeout_ms) < unclear_ms) {
      problems.push_back(name + " is within " + ms_text(unclear_ms) + " (one platform/state period) of " +
                         "confirm_timeout_ms, so the result would be random");
    }
  }
  const double latest_ms = limits.confirm_timeout_ms + limits.late_tolerance_ms;
  if (limits.watch_s * kMsPerS <= latest_ms) {
    problems.push_back("watch_s must be longer than the latest warning, at " + ms_text(latest_ms));
  }
  return problems;
}

std::vector<FixtureLine> platform_messages(const Json& platform_state) {
  std::vector<FixtureLine> lines;
  for (const bool is_e_stop : {false, true}) {
    Json message = platform_state;
    message[kIsEStopField] = is_e_stop;
    lines.push_back({0.0, std::string(topics::kPlatformState), message});
  }
  return lines;
}

std::string case_name(std::size_t number, const EStopCase& e_stop_case) {
  const std::string name = "case " + std::to_string(number);
  if (!e_stop_case.answer_after_ms) {
    return name + " (no answer)";
  }
  return name + (is_live(e_stop_case) ? " (answer at " : " (replayed answer at ") +
         ms_text(*e_stop_case.answer_after_ms) + ")";
}

std::vector<CheckResult> check_warning(const EStopCase& e_stop_case, double click_s, std::optional<double> answered_s,
                                       const std::vector<BannerChange>& changes, const WarningLimits& limits) {
  const std::optional<double> confirmed_s = is_live(e_stop_case) ? answered_s : std::nullopt;
  const BannerChange* on = first_change(changes, true, click_s);
  const std::optional<double> on_ms = on ? std::optional<double>(whole_ms(click_s, on->t_s)) : std::nullopt;
  if (confirmed_s && (*confirmed_s - click_s) * kMsPerS < limits.confirm_timeout_ms) {
    return {{"no warning after a confirmation in time", !on_ms,
             on_ms ? "warning at " + ms_text(*on_ms) : "confirmed at " + ms_text(whole_ms(click_s, *confirmed_s))}};
  }
  const double earliest_ms = limits.confirm_timeout_ms - limits.early_tolerance_ms;
  const double latest_ms = limits.confirm_timeout_ms + limits.late_tolerance_ms;
  std::vector<CheckResult> results{
      {"warning after " + ms_text(limits.confirm_timeout_ms),
       on_ms && *on_ms >= earliest_ms && *on_ms <= latest_ms,
       on_ms ? ms_text(*on_ms) + ", allowed " + short_text(earliest_ms) + ".." + short_text(latest_ms) : "no warning"}};
  if (on == nullptr) {
    return results;  // a warning that never came can neither stay on nor be cleared
  }
  // The app's clock can be a little behind the test's, so the warning can look cleared just before the confirmation.
  const std::optional<double> cleared_from_s =
      confirmed_s ? std::optional<double>(*confirmed_s - kClockDifferenceMs / kMsPerS) : std::nullopt;
  results.push_back(check_stays_on(*on, first_change(changes, false, on->t_s), click_s, cleared_from_s));
  if (confirmed_s) {
    results.push_back(check_cleared(changes, *confirmed_s, *cleared_from_s, limits.late_tolerance_ms));
  }
  return results;
}

}  // namespace ondos::control_station::requirement_tests
