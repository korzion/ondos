// The C requirement tests of `run_test <TEST-ID>` (vision/cpp/run_test.cpp), one function each, as in
// vision/run_test.py. The other C tests are still in run_test.py until they are ported (#305, #307 and the tests of
// Talha's parts).
#pragma once

#include "ondos/test_suite.h"

namespace ondos::vision::requirement_tests {

// C-T2 Delay (C-R2): every frame_age_ms of vision/ball in a recorded game is below the limit.
void c_t2(TestContext& t);

}  // namespace ondos::vision::requirement_tests
