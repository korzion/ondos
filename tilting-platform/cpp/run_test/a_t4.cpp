// A-T4 State publishing (A-R4): starts the real bridge and only listens to platform/state and glove/state. It
// publishes nothing, so it cannot change what it measures. See fixtures/A-T4/README.md.
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "a_tests.h"
#include "bridge_process.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"
#include "state_checks.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

using Seconds = std::chrono::duration<double>;

constexpr std::chrono::milliseconds kFirstMessageWatchTime{200};

std::chrono::milliseconds to_ms(Seconds time) { return std::chrono::duration_cast<std::chrono::milliseconds>(time); }

void wait_for_first_platform_state(TestContext& t, BridgeProcess& bridge, Seconds limit) {
  const auto deadline = std::chrono::steady_clock::now() + limit;
  while (t.observe({std::string(topics::kPlatformState)}, kFirstMessageWatchTime).empty()) {
    if (bridge.has_exited() || std::chrono::steady_clock::now() >= deadline) {
      throw std::runtime_error(bridge.silent_reason());
    }
  }
}

void report(TestContext& t, const CheckResult& result) { t.check(result.name, result.ok, result.detail); }

}  // namespace

void a_t4(TestContext& t, const BusOptions& broker) {
  const Json params = t.load_json("params.json");
  const Seconds monitor_time(params.at("monitor_s").get<double>());
  const std::vector<std::string> state_topics{std::string(topics::kPlatformState), std::string(topics::kGloveState)};

  require_no_bridge(t);
  BridgeProcess bridge(t.test_id(), params.at("serial_port").get<std::string>(), broker);
  wait_for_first_platform_state(t, bridge, Seconds(params.at("bridge_start_timeout_s").get<double>()));
  // The bridge's first messages come while it is still starting.
  std::this_thread::sleep_for(Seconds(params.at("warmup_s").get<double>()));

  std::cout << "  watching " << state_topics[0] << ", " << state_topics[1] << " for " << monitor_time.count() << " s"
            << std::endl;
  Window window;
  const std::vector<ObservedMessage> messages =
      t.observe(state_topics, to_ms(monitor_time), [&window] { window.start_s = now_s(); });
  window.end_s = window.start_s + monitor_time.count();

  for (const std::string& topic : state_topics) {
    const Arrivals arrivals = arrivals_between(messages, topic, window);
    report(t, check_fields(topic, arrivals));
    report(t, check_rate(topic, arrivals, window, params.at("min_rate_hz").get<double>()));
    report(t, check_gaps(topic, arrivals, window, params.at("max_gap_ms").get<double>()));
  }
}

}  // namespace ondos::tilting_platform::requirement_tests
