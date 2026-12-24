// D-T1 (AI in training environment, D-R1) and D-T2 (AI vs PID, D-R2) of auto_controller_run_test.
#pragma once

#include "ondos/test_suite.h"

namespace ondos::auto_controller::test_runner {

void run_d_t1(TestContext& t);
void run_d_t2(TestContext& t);

}  // namespace ondos::auto_controller::test_runner
