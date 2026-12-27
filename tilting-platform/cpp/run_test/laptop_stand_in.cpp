#include "laptop_stand_in.h"

#include <stdexcept>
#include <utility>

#include "ondos/clock.h"
#include "ondos/generated/topics.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

constexpr char kGameManager[] = "game_manager";
constexpr char kController[] = "auto_controller";
constexpr char kReplay[] = "replay";
constexpr char kGameId[] = "20261204-140500";
constexpr char kModelVersion[] = "a-t3";  // ai/target_tilt needs one; the bridge does not read it
constexpr char kPlatformKey[] = "platform";
constexpr char kMaxTiltVariable[] = "max_tilt_deg";
constexpr int kDistanceToExitCells = 4;
constexpr double kMsPerS = 1000.0;
constexpr Seconds kConnectLimit{5.0};
constexpr std::chrono::milliseconds kConditionPollPeriod{20};

std::chrono::milliseconds to_ms(Seconds time) { return std::chrono::duration_cast<std::chrono::milliseconds>(time); }

std::chrono::milliseconds period_of(double rate_hz) { return to_ms(Seconds(1.0 / rate_hz)); }

}  // namespace

LaptopStandIn::LaptopStandIn(const BusOptions& broker, double game_state_rate_hz)
    : game_manager_(loop_, kGameManager, broker),
      controller_(loop_, kController, broker),
      replay_(loop_, kReplay, broker),
      game_state_period_(period_of(game_state_rate_hz)) {
  game_manager_.subscribe<msg::PlatformState>([this](const Delivered<msg::PlatformState>& received) {
    platform_states_.push_back({received.t_recv_s, received.message});
  });
  game_manager_.subscribe(topics::variables_spec(kPlatformKey),
                          [this](const ReceivedMessage& received) { read_variables_spec(received); });
}

LaptopStandIn::~LaptopStandIn() {
  if (game_manager_.is_connected()) {
    game_manager_.clear_retained(topics::kGameState);
  }
  game_manager_.close();
  controller_.close();
  replay_.close();
}

void LaptopStandIn::connect() {
  game_manager_.connect();
  controller_.connect();
  replay_.connect();
  const auto are_connected = [this] {
    return game_manager_.is_connected() && controller_.is_connected() && replay_.is_connected();
  };
  if (!wait_until(are_connected, kConnectLimit)) {
    throw std::runtime_error("the test cannot connect to the broker");
  }
  loop_.call_every(game_state_period_, [this] { send_game_state(); });
}

void LaptopStandIn::run_for(Seconds time) {
  loop_.call_after(to_ms(time), [this] { loop_.stop(); });
  loop_.run();
}

bool LaptopStandIn::wait_until(const std::function<bool()>& condition, Seconds limit) {
  const auto deadline = MonotonicClock::now() + limit;
  while (!condition()) {
    if (MonotonicClock::now() >= deadline) {
      return false;
    }
    run_for(kConditionPollPeriod);
  }
  return true;
}

void LaptopStandIn::set_game(msg::State state, msg::Mode mode, const std::string& maze_id, double age_ms) {
  msg::GameState game;
  game.state = state;
  game.mode = mode;
  game.game_id = kGameId;
  game.maze_id = maze_id;
  game.cell = Cell{0, 0};
  game.distance_to_exit_cells = kDistanceToExitCells;
  game_ = std::move(game);
  game_state_age_s_ = age_ms / kMsPerS;
}

void LaptopStandIn::stream_target(const TargetCase& target_case, double rate_hz, Seconds time) {
  send_target(target_case);
  const auto timer = loop_.call_every(period_of(rate_hz), [this, target_case] { send_target(target_case); });
  run_for(time);
  loop_.cancel(timer);
}

std::optional<msg::PlatformState> LaptopStandIn::latest_platform_state() const {
  if (platform_states_.empty()) {
    return std::nullopt;
  }
  return platform_states_.back().state;
}

std::vector<msg::PlatformState> LaptopStandIn::platform_states_between(double start_s, double end_s) const {
  std::vector<msg::PlatformState> states;
  for (const TimedState& timed : platform_states_) {
    if (timed.t_recv_s >= start_s && timed.t_recv_s <= end_s) {
      states.push_back(timed.state);
    }
  }
  return states;
}

std::optional<double> LaptopStandIn::max_tilt_deg() const { return max_tilt_deg_; }

// With an envelope of its own: publish() would stamp an outdated game/state with the current time.
void LaptopStandIn::send_game_state() {
  if (!game_) {
    return;
  }
  Json message = message_fields(*game_);
  message["timestamp_s"] = now_s() - game_state_age_s_;
  message["seq"] = game_state_seq_++;
  message["version"] = MessageTraits<msg::GameState>::version;
  message["writer"] = kGameManager;
  game_manager_.publish_raw(topics::kGameState, message);
}

void LaptopStandIn::send_target(const TargetCase& target_case) {
  Bus& writer = target_case.is_replay ? replay_ : controller_;
  const std::int64_t ball_seq = ball_seq_++;
  if (target_case.is_ai_target) {
    writer.publish(msg::AiTargetTilt{target_case.target_x_deg, target_case.target_y_deg, kModelVersion, ball_seq,
                                     target_case.target_maze_id});
  } else {
    writer.publish(msg::ControlTargetTilt{target_case.target_x_deg, target_case.target_y_deg, ball_seq,
                                          target_case.target_maze_id});
  }
}

void LaptopStandIn::read_variables_spec(const ReceivedMessage& received) {
  if (received.is_retained) {
    return;  // left by a bridge that ran before the test
  }
  for (const Json& variable : received.message.at("variables")) {
    if (variable.at("name") == kMaxTiltVariable) {
      max_tilt_deg_ = variable.at("value").get<double>();
    }
  }
}

}  // namespace ondos::tilting_platform::requirement_tests
