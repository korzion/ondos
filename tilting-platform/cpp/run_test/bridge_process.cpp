#include "bridge_process.h"

#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>

#include "ondos/generated/topics.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

namespace fs = std::filesystem;

constexpr std::chrono::milliseconds kOtherBridgeWatchTime{500};
constexpr std::chrono::seconds kStopLimit{5};
constexpr std::chrono::milliseconds kStopPollPeriod{20};

}  // namespace

void require_no_bridge(TestContext& t) {
  if (!t.observe({std::string(topics::kPlatformState)}, kOtherBridgeWatchTime).empty()) {
    throw std::runtime_error("platform/state is already on the bus: stop the running bridge, the test starts its own");
  }
}

BridgeProcess::BridgeProcess(const std::string& test_id, const std::string& serial_port, const BusOptions& broker)
    : serial_port_(serial_port), log_file_(fs::temp_directory_path() / ("ondos-" + test_id + "-bridge.log")) {
  const fs::path variables_file = fs::temp_directory_path() / ("ondos-" + test_id + "-bridge-config.json");
  fs::remove(variables_file);  // values left by an earlier run
  const launcher::Command command{fs::u8path(ONDOS_BRIDGE_EXECUTABLE),
                                  {"--config", variables_file.u8string(), "--port", serial_port, "--broker-host",
                                   broker.host, "--broker-port", std::to_string(broker.port)},
                                  fs::u8path(ONDOS_MODULE_DIR)};
  process_ = std::make_unique<launcher::ChildProcess>(command, log_file_);
  std::cout << "  bridge on " << serial_port_ << ", its log: " << log_file_.u8string() << std::endl;
}

BridgeProcess::~BridgeProcess() {
  process_->request_stop();
  const auto deadline = std::chrono::steady_clock::now() + kStopLimit;
  while (process_->is_running() && std::chrono::steady_clock::now() < deadline) {
    std::this_thread::sleep_for(kStopPollPeriod);
  }
}

bool BridgeProcess::has_exited() { return process_->exit_code().has_value(); }

std::string BridgeProcess::silent_reason() {
  if (has_exited()) {
    return "the bridge stopped, see " + log_file_.u8string();
  }
  return "no platform/state from the bridge: is the board (or pretend_esp32) on " + serial_port_ + "?";
}

}  // namespace ondos::tilting_platform::requirement_tests
