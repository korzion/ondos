// Stands in for the laptop programs around the bridge, for A-T3: GameManager (game/state at a fixed rate, with any
// state, mode, maze_id and age), the Auto Controller and the replay tool (target tilts). It records every
// platform/state and reads the platform variables that the bridge reports. GameManager, the controllers and the replay
// tool must not run during the test.
//
// Everything runs in the test's own thread: the messages and timers are handled while the test is in run_for() or
// wait_until().
#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"
#include "target_checks.h"

namespace ondos::tilting_platform::requirement_tests {

using Seconds = std::chrono::duration<double>;

class LaptopStandIn {
 public:
  LaptopStandIn(const BusOptions& broker, double game_state_rate_hz);
  // Leaves no retained game/state behind.
  ~LaptopStandIn();
  LaptopStandIn(const LaptopStandIn&) = delete;
  LaptopStandIn& operator=(const LaptopStandIn&) = delete;
  LaptopStandIn(LaptopStandIn&&) = delete;
  LaptopStandIn& operator=(LaptopStandIn&&) = delete;

  // Throws std::runtime_error if the broker does not answer.
  void connect();

  void run_for(Seconds time);
  // Runs until the condition holds; false if it does not within the limit.
  bool wait_until(const std::function<bool()>& condition, Seconds limit);

  // From the next game/state on, it has these values and a timestamp_s this far in the past.
  void set_game(msg::State state, msg::Mode mode, const std::string& maze_id, double age_ms);

  // Sends the target of the case at this rate for this time.
  void stream_target(const TargetCase& target_case, double rate_hz, Seconds time);

  // Empty before the first platform/state.
  [[nodiscard]] std::optional<msg::PlatformState> latest_platform_state() const;
  // The states that arrived between the two times of now_s().
  [[nodiscard]] std::vector<msg::PlatformState> platform_states_between(double start_s, double end_s) const;
  // From the platform/variables_spec of the bridge that the test started; empty until it arrives.
  [[nodiscard]] std::optional<double> max_tilt_deg() const;

 private:
  void send_game_state();
  void send_target(const TargetCase& target_case);
  void read_variables_spec(const ReceivedMessage& received);

  EventLoop loop_;
  Bus game_manager_;
  Bus controller_;
  Bus replay_;
  std::chrono::milliseconds game_state_period_;

  std::optional<msg::GameState> game_;  // empty: no game/state is sent
  double game_state_age_s_ = 0.0;
  std::uint64_t game_state_seq_ = 0;
  std::int64_t ball_seq_ = 0;

  struct TimedState {
    double t_recv_s = 0.0;
    msg::PlatformState state;
  };
  std::vector<TimedState> platform_states_;
  std::optional<double> max_tilt_deg_;
};

}  // namespace ondos::tilting_platform::requirement_tests
