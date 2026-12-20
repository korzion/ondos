// GameManager background process (E.5, IF-03): connects to the broker, feeds GameManager and runs its 10 Hz tick.
//
//   game_manager [mqtt://host:port]      (default: the station broker of shared/interfaces/constants.json)
//
// The broker address has the form the TypeScript version took, so the E test runner can start either one.
#include <chrono>
#include <csignal>
#include <cstddef>
#include <exception>
#include <iostream>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#include "game_manager/game_limits.h"
#include "game_manager/game_manager.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr std::string_view kMqttScheme = "mqtt://";
constexpr std::string_view kVisionProgram = "vision";
constexpr std::chrono::milliseconds kConnectPollPeriod{10};
constexpr std::chrono::milliseconds kStopPollPeriod{50};

volatile std::sig_atomic_t g_is_stop_requested = 0;

extern "C" void request_stop(int /*signal*/) { g_is_stop_requested = 1; }

// A signal handler may only set a flag; the loop checks it and stops itself.
void stop_on_signal(EventLoop& loop) {
  std::signal(SIGINT, request_stop);
  std::signal(SIGTERM, request_stop);
#ifdef SIGBREAK
  std::signal(SIGBREAK, request_stop);  // CTRL_BREAK_EVENT, which the Windows test runners send
#endif
  loop.call_every(kStopPollPeriod, [&loop] {
    if (g_is_stop_requested != 0) {
      loop.stop();
    }
  });
}

// "mqtt://host:port" -> host and port; empty options for no argument.
BusOptions parse_broker_url(int argc, char** argv) {
  BusOptions options;
  if (argc < 2) {
    return options;
  }
  std::string_view url(argv[1]);
  if (url.substr(0, kMqttScheme.size()) == kMqttScheme) {
    url.remove_prefix(kMqttScheme.size());
  }
  const std::size_t colon = url.rfind(':');
  if (colon == std::string_view::npos) {
    options.host = std::string(url);
    return options;
  }
  options.host = std::string(url.substr(0, colon));
  options.port = std::stoi(std::string(url.substr(colon + 1)));
  return options;
}

void subscribe_inputs(Bus& bus, GameManager& game_manager) {
  bus.subscribe<msg::CsCommand>([&](const Delivered<msg::CsCommand>& m) { game_manager.on_command(m); });
  bus.subscribe<msg::VisionBall>([&](const Delivered<msg::VisionBall>& m) { game_manager.on_ball(m); });
  bus.subscribe<msg::VisionMaze>([&](const Delivered<msg::VisionMaze>& m) { game_manager.on_maze(m); });
  bus.subscribe<msg::PlanDistanceMap>(
      [&](const Delivered<msg::PlanDistanceMap>& m) { game_manager.on_distance_map(m); });
  bus.subscribe<msg::PlanRoute>([&](const Delivered<msg::PlanRoute>& m) { game_manager.on_route(m); });
  bus.subscribe<msg::VisionEditState>(
      [&](const Delivered<msg::VisionEditState>& m) { game_manager.on_edit_state(m); });
  bus.subscribe<msg::PlatformState>(
      [&](const Delivered<msg::PlatformState>& m) { game_manager.on_platform_state(m); });
  bus.subscribe<msg::GloveState>([&](const Delivered<msg::GloveState>& m) { game_manager.on_glove_state(m); });
  bus.subscribe(topics::cs_variables(kGameKey),
                [&](const ReceivedMessage& m) { game_manager.on_variables(m.message); });
  bus.subscribe(topics::sys_online(kVisionProgram), [&](const ReceivedMessage& m) {
    game_manager.on_online(kVisionProgram, m.message.is_boolean() && m.message.get<bool>());
  });
}

// The program: the bus, the retained game/state of a previous run and then GameManager with its heartbeat.
class GameManagerProgram {
 public:
  GameManagerProgram(EventLoop& loop, BusOptions options)
      : loop_(loop), bus_(loop, std::string(kGameManagerProgram), std::move(options)) {}

  // Section 5.4: listen for the retained game/state of a previous run, then wait for the broker.
  void start() {
    previous_subscription_ = bus_.subscribe<msg::GameState>(
        [this](const Delivered<msg::GameState>& m) { previous_state_ = m.message; });
    bus_.connect();
    connect_poll_ = loop_.call_every(kConnectPollPeriod, [this] { wait_for_connection(); });
  }

  void close() { bus_.close(); }

 private:
  // The retained message arrives right after the subscription is made on connect; give it RETAINED_STATE_WAIT.
  void wait_for_connection() {
    if (!bus_.is_connected()) {
      return;
    }
    loop_.cancel(*connect_poll_);
    loop_.call_after(kRetainedStateWait, [this] { start_game_manager(); });
  }

  void start_game_manager() {
    bus_.unsubscribe(*previous_subscription_);
    const auto publish = [this](std::string_view topic, Json fields) { bus_.publish(topic, std::move(fields)); };
    game_manager_.emplace(publish, now_s, previous_state_);
    // Section 5.4: publish the aborted game of a previous run before the retained maze can lead to ready.
    game_manager_->tick(now_s());
    subscribe_inputs(bus_, *game_manager_);
    loop_.call_every(kHeartbeatPeriod, [this] { game_manager_->tick(now_s()); });
  }

  EventLoop& loop_;
  Bus bus_;
  std::optional<SubscriptionId> previous_subscription_;
  std::optional<EventLoop::TimerId> connect_poll_;
  std::optional<msg::GameState> previous_state_;
  std::optional<GameManager> game_manager_;
};

}  // namespace
}  // namespace ondos::control_station

int main(int argc, char** argv) {
  try {
    ondos::EventLoop loop;
    ondos::control_station::GameManagerProgram program(loop, ondos::control_station::parse_broker_url(argc, argv));
    ondos::control_station::stop_on_signal(loop);
    program.start();
    loop.run();
    program.close();
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "game_manager: " << error.what() << std::endl;
    return 1;
  }
}
