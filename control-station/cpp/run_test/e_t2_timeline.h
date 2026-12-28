// The messages of a whole E-T2 run, made from the files in fixtures/E-T2/ (see its README): the streams of
// telemetry.json play the whole time, and every step_s one step of steps.json is applied on top.
#pragma once

#include <string>
#include <vector>

#include "ondos/recording.h"
#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

// The time from one step to the next, on the fixture clock.
struct StepInterval {
  std::string label;  // the step that starts it, for the PASS/FAIL lines
  double end_s = 0.0;
  bool is_route_valid = false;  // the status of the last plan/route sent
};

struct Timeline {
  std::vector<FixtureLine> lines;       // sorted by t_s
  std::vector<StepInterval> intervals;  // the first one is the time before the first step
};

// Throws std::exception (what is wrong, for the person who edited the files) if the files cannot be used.
Timeline build_timeline(const TestContext& t, double step_s);

}  // namespace ondos::control_station::requirement_tests
