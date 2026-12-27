// The E requirement tests of `run_test <TEST-ID>` (control-station/cpp/run_test.cpp), one function each. The other
// E tests are still in run_test.py until they are ported (#334).
#pragma once

#include "ondos/bus.h"
#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

// E-T2 Button states (E-R2): in every game state exactly the buttons of the IF-07 table are enabled, and E-stop is
// always enabled. Starts the app and the real GameManager; the fixture plays the other modules.
void e_t2(TestContext& t, const BusOptions& broker);

}  // namespace ondos::control_station::requirement_tests
