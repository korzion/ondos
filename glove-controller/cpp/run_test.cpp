// run_test of B · Glove Controller (CONTRIBUTING rule 7, #295): `run_test <TEST-ID>`, inputs in
// glove-controller/fixtures/<TEST-ID>/. The same tests and lines as glove-controller/run_test.py.
#include "b_tests.h"
#include "ondos/test_suite.h"

int main(int argc, char** argv) {
  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  ondos::glove_controller::requirement_tests::add_b_tests(suite);
  return suite.main(argc, argv);
}
