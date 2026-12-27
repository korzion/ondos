// run_test of E · Control Station (CONTRIBUTING rule 7): `run_test <TEST-ID>`, inputs in
// control-station/fixtures/<TEST-ID>/. The other E tests are still in run_test.py until they are ported (#334).
#include <exception>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>

#include "ondos/bus.h"
#include "ondos/generated/topics.h"
#include "ondos/test_suite.h"
#include "program_support/program_support.h"
#include "run_test/e_tests.h"

namespace {

// The value of "--name value" or "--name=value".
std::optional<std::string> option_value(int argc, char** argv, std::string_view name) {
  const std::string with_equals = std::string(name) + "=";
  for (int i = 1; i < argc; ++i) {
    const std::string argument = argv[i];
    if (argument == name && i + 1 < argc) {
      return argv[i + 1];
    }
    if (argument.rfind(with_equals, 0) == 0) {
      return argument.substr(with_equals.size());
    }
  }
  return std::nullopt;
}

// The programs that a test starts need the broker's address, which TestContext does not give (run_test of D has the
// same workaround). Remove once ondos::TestContext exposes host() and port().
ondos::BusOptions broker_from_arguments(int argc, char** argv) {
  ondos::BusOptions broker;
  broker.host = option_value(argc, argv, "--host").value_or(std::string(ondos::constants::kBrokerHost));
  const auto port = option_value(argc, argv, "--port");
  broker.port = port ? ondos::control_station::parse_port(*port) : ondos::constants::kBrokerTcpPort;
  return broker;
}

}  // namespace

int main(int argc, char** argv) {
  namespace e = ondos::control_station::requirement_tests;
  ondos::BusOptions broker;
  try {
    broker = broker_from_arguments(argc, argv);
  } catch (const std::exception& error) {
    std::cerr << "run_test: " << error.what() << std::endl;
    return ondos::kExitNotImplemented;
  }
  ondos::TestSuite suite(ONDOS_MODULE_DIR);
  suite.add("E-T2", "Button states", "E-R2", [&broker](ondos::TestContext& t) { e::e_t2(t, broker); });
  suite.add("E-T3", "Commands", "E-R2", [&broker](ondos::TestContext& t) { e::e_t3(t, broker); });
  suite.add("E-T4", "E-stop not confirmed", "E-R2",
            [&broker](ondos::TestContext& t) { e::e_t4(t, broker); });
  suite.add("E-T5", "Variables", "E-R3", [&broker](ondos::TestContext& t) { e::e_t5(t, broker); });
  return suite.main(argc, argv);
}
