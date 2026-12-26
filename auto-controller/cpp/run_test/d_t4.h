// D-T4 (Only valid commands, D-R4) helper for auto_controller_run_test.
#pragma once

#include <string>

#include "ondos/test_suite.h"

namespace ondos::auto_controller::test_runner {

void run_d_t4(ondos::TestContext& t, const std::string& host, int port);

}  // namespace ondos::auto_controller::test_runner
