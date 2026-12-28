// The E requirement tests of `run_test <TEST-ID>` (control-station/cpp/run_test.cpp), one function each. The other
// E tests are still in run_test.py until they are ported (#334).
#pragma once

#include "ondos/bus.h"
#include "ondos/test_suite.h"

namespace ondos::control_station::requirement_tests {

// E-T2 Button states (E-R2): in every game state exactly the buttons of the IF-07 table are enabled, and E-stop is
// always enabled. Starts the app and the real GameManager; the fixture plays the other modules.
void e_t2(TestContext& t, const BusOptions& broker);

// E-T3 Commands (E-R2): a person presses every button, and its correct command is on the bus within 100 ms. Starts
// the app; the test plays GameManager, so that the button to press is enabled.
void e_t3(TestContext& t, const BusOptions& broker);

// E-T4 E-stop not confirmed (E-R2): a person presses E-STOP, and the warning comes after 1 s unless the platform
// confirms the E-stop first. Starts the app; the test plays the platform.
void e_t4(TestContext& t, const BusOptions& broker);

// E-T5 Variables (E-R3): the app builds a control for every variable of a made-up module, and shows the value the
// module reports back when a person changes one. Starts the app; the test plays the module.
void e_t5(TestContext& t, const BusOptions& broker);

}  // namespace ondos::control_station::requirement_tests
