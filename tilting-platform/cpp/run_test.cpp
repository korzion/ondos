// run_test of A · Tilting Platform (CONTRIBUTING rule 7): `run_test <TEST-ID>`, inputs in
// tilting-platform/fixtures/<TEST-ID>/. The other A tests are still in run_test.py until they are ported (#293).
#include <string>
#include <string_view>

#include "a_tests.h"
#include "ondos/bus.h"
#include "ondos/generated/topics.h"
#include "ondos/test_suite.h"

namespace {

// The value of "--name value" or "--name=value", the last one if it is given twice (as TestSuite::main).
std::string option_value(int argc, char** argv, std::string_view name, const std::string& default_value) {
  const std::string with_equals = std::string(name) + "=";
  std::string value = default_value;
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == name && i + 1 < argc) {
      value = argv[++i];
    } else if (argument.rfind(with_equals, 0) == 0) {
      value = argument.substr(with_equals.size());
    }
  }
  return value;
}

// The bridge that a test starts needs the broker's address, which TestContext does not give (run_test of D has the
// same workaround). Called inside a test, after TestSuite::main has checked the options.
ondos::BusOptions broker_from_arguments(int argc, char** argv) {
  ondos::BusOptions broker;
  broker.host = option_value(argc, argv, "--host", std::string(ondos::constants::kBrokerHost));
  broker.port = std::stoi(option_value(argc, argv, "--port", std::to_string(ondos::constants::kBrokerTcpPort)));
  return broker;
}

}  // namespace

int main(int argc, char** argv) {
  namespace a = ondos::tilting_platform::requirement_tests;
  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("A-T2", "Glove control", "A-R2",
            [argc, argv](ondos::TestContext& t) { a::a_t2(t, broker_from_arguments(argc, argv)); });
  suite.add("A-T3", "Laptop commands", "A-R3",
            [argc, argv](ondos::TestContext& t) { a::a_t3(t, broker_from_arguments(argc, argv)); });
  suite.add("A-T4", "State publishing", "A-R4",
            [argc, argv](ondos::TestContext& t) { a::a_t4(t, broker_from_arguments(argc, argv)); });
  return suite.main(argc, argv);
}
