// run_test of C · Vision (CONTRIBUTING rule 7): `run_test <TEST-ID>`, inputs in vision/fixtures/<TEST-ID>/.
#include "c_tests.h"
#include "ondos/test_suite.h"

int main(int argc, char** argv) {
  namespace c = ondos::vision::requirement_tests;
  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("C-T1", "Position accuracy", "C-R1", c::c_t1);
  suite.add("C-T2", "Delay", "C-R2", c::c_t2);
  suite.add("C-T3", "Maze scan", "C-R3", c::c_t3);
  suite.add("C-T4", "Exit detection", "C-R4", c::c_t4);
  suite.add("C-T5", "Lost ball", "C-R5", c::c_t5);
  suite.add("C-T6", "Wall hits", "C-R6", c::c_t6);
  suite.add("C-T7", "Route", "C-R7", c::c_t7);
  suite.add("C-T8", "Maze change", "C-R8", c::c_t8);
  suite.add("C-T9", "False pauses", "C-R9", c::c_t9);
  return suite.main(argc, argv);
}
