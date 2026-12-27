// A-T3 Laptop commands (A-R3): starts the real bridge and sends it valid, invalid and outdated target tilts, as the
// laptop programs would. See fixtures/A-T3/README.md.
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "a_tests.h"
#include "bridge_process.h"
#include "laptop_stand_in.h"
#include "ondos/clock.h"
#include "target_checks.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr char kStartMazeId[] = "demo";

// params.json, without serial_port.
struct Params {
  explicit Params(const Json& file)
      : bridge_start_timeout(file.at("bridge_start_timeout_s").get<double>()),
        game_state_rate_hz(file.at("game_state_rate_hz").get<double>()),
        target_rate_hz(file.at("target_rate_hz").get<double>()),
        settle(file.at("settle_s").get<double>()),
        stream(file.at("stream_s").get<double>()),
        after_stream(file.at("after_stream_s").get<double>()),
        level_timeout(file.at("level_timeout_s").get<double>()),
        tolerance_deg(file.at("tolerance_deg").get<double>()) {}

  Seconds bridge_start_timeout;
  double game_state_rate_hz;
  double target_rate_hz;
  Seconds settle;
  Seconds stream;
  Seconds after_stream;
  Seconds level_timeout;
  double tolerance_deg;
};

std::string state_text(const std::optional<msg::PlatformState>& state) {
  return state ? message_fields(*state).dump() : "no platform/state";
}

// Waits for platform/state and platform/variables_spec from the bridge; returns max_tilt_deg.
double wait_for_bridge(LaptopStandIn& laptop, BridgeProcess& bridge, const Params& params) {
  const auto has_state = [&] { return laptop.latest_platform_state().has_value(); };
  laptop.wait_until([&] { return has_state() || bridge.has_exited(); }, params.bridge_start_timeout);
  if (!has_state()) {
    throw std::runtime_error(bridge.silent_reason());
  }
  // A message of its own, so it may arrive a moment later.
  if (!laptop.wait_until([&] { return laptop.max_tilt_deg().has_value(); }, params.bridge_start_timeout)) {
    throw std::runtime_error("no platform/variables_spec from the bridge");
  }
  return *laptop.max_tilt_deg();
}

// Waits until the board follows commands: no E-stop and no fault.
void wait_until_board_takes_commands(LaptopStandIn& laptop, const Params& params) {
  laptop.set_game(msg::State::kPlaying, msg::Mode::kAi, kStartMazeId, 0.0);  // so the board sees the laptop
  const auto takes_commands = [&] {
    const auto state = laptop.latest_platform_state();
    return state && !state->is_e_stop && state->fault == msg::Fault::kNone;
  };
  if (!laptop.wait_until(takes_commands, params.level_timeout)) {
    throw std::runtime_error("the platform does not take commands: " + state_text(laptop.latest_platform_state()) +
                             " (clear the E-stop; on the board, keep the plate level until the IMU is calibrated)");
  }
}

CheckResult run_case(LaptopStandIn& laptop, const TargetCase& target_case, const Params& params, double max_tilt_deg) {
  laptop.set_game(target_case.state, target_case.mode, target_case.maze_id, target_case.game_state_age_ms);
  laptop.run_for(params.settle);  // the board gets the new HostState first

  const double stream_start_s = now_s();
  laptop.stream_target(target_case, params.target_rate_hz, params.stream);
  const double stream_end_s = now_s();
  laptop.run_for(params.after_stream);  // a rejected target must not move the plate late either

  if (target_case.is_applied_expected) {
    return check_applied(target_case, laptop.platform_states_between(stream_start_s, stream_end_s), max_tilt_deg,
                         params.tolerance_deg);
  }
  return check_rejected(target_case, laptop.platform_states_between(stream_start_s, now_s()), params.tolerance_deg);
}

// The next case starts from a level plate: no targets come, so the command timeout levels it.
void wait_until_level(LaptopStandIn& laptop, const TargetCase& target_case, const Params& params) {
  const auto has_levelled = [&] {
    const auto state = laptop.latest_platform_state();
    return state && state->source == msg::PlatformSource::kNone && is_level(*state, params.tolerance_deg);
  };
  if (!laptop.wait_until(has_levelled, params.level_timeout)) {
    throw std::runtime_error("the plate did not level after '" + target_case.name +
                             "': " + state_text(laptop.latest_platform_state()));
  }
}

}  // namespace

void a_t3(TestContext& t, const BusOptions& broker) {
  const Json params_file = t.load_json("params.json");
  const Params params(params_file);
  const std::vector<TargetCase> cases = target_cases_from(t.load_json("cases.json"));

  require_no_bridge(t);
  LaptopStandIn laptop(broker, params.game_state_rate_hz);
  laptop.connect();
  BridgeProcess bridge(t.test_id(), params_file.at("serial_port").get<std::string>(), broker);
  const double max_tilt_deg = wait_for_bridge(laptop, bridge, params);
  std::cout << "  max_tilt_deg = " << max_tilt_deg << " (from platform/variables_spec)" << std::endl;
  wait_until_board_takes_commands(laptop, params);

  for (const TargetCase& target_case : cases) {
    const CheckResult result = run_case(laptop, target_case, params, max_tilt_deg);
    t.check(result.name, result.ok, result.detail);
    wait_until_level(laptop, target_case, params);
  }
}

}  // namespace ondos::tilting_platform::requirement_tests
