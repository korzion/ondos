// The real bridge as a child process, for the A tests that start it themselves. The program is the platform_bridge of
// the same build. It gets a variables file of its own, so it starts with the defaults and does not touch the
// station's values.
#pragma once

#include <filesystem>
#include <memory>
#include <string>

#include "child_process.h"
#include "ondos/bus.h"
#include "ondos/test_suite.h"

namespace ondos::tilting_platform::requirement_tests {

// Throws if platform/state is already on the bus: the test starts its own bridge, so none may run already.
void require_no_bridge(TestContext& t);

class BridgeProcess {
 public:
  // serial_port as params.json gives it. The bridge's log goes to the temp folder; its path is printed.
  // Throws std::runtime_error if the bridge cannot start.
  BridgeProcess(const std::string& test_id, const std::string& serial_port, const BusOptions& broker);
  // Asks the bridge to stop, and kills it if it does not.
  ~BridgeProcess();
  BridgeProcess(const BridgeProcess&) = delete;
  BridgeProcess& operator=(const BridgeProcess&) = delete;
  BridgeProcess(BridgeProcess&&) = delete;
  BridgeProcess& operator=(BridgeProcess&&) = delete;

  [[nodiscard]] bool has_exited();

  // Why no platform/state came from the bridge.
  [[nodiscard]] std::string silent_reason();

 private:
  std::string serial_port_;
  std::filesystem::path log_file_;
  std::unique_ptr<launcher::ChildProcess> process_;
};

}  // namespace ondos::tilting_platform::requirement_tests
