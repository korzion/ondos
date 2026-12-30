// The A requirement tests in C++, one function each. broker is where the programs that a test starts connect to.
#pragma once

#include "ondos/bus.h"
#include "ondos/test_suite.h"

namespace ondos::tilting_platform::requirement_tests {

void a_t2(TestContext& t, const BusOptions& broker);
void a_t3(TestContext& t, const BusOptions& broker);
void a_t4(TestContext& t, const BusOptions& broker);

}  // namespace ondos::tilting_platform::requirement_tests
