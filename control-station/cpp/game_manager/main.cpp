// GameManager background process (E.5, IF-03): connects to the broker, feeds GameManager and runs its 10 Hz tick. It
// starts with the values of its variables file and saves them after a change (IF-07, C++ versions).
//
//   game_manager [mqtt://host:port] [--config FILE]      (see game_manager_options.h)
#include <chrono>
#include <exception>
#include <filesystem>
#include <iostream>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "game_manager/game_limits.h"
#include "game_manager/game_manager.h"
#include "game_manager/game_manager_options.h"
#include "game_manager/variables_file.h"
#include "game_manager/variables_saver.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/topics.h"
#include "program_support/program_support.h"

namespace ondos::control_station {
namespace {

constexpr std::string_view kVisionProgram = "vision";
constexpr std::chrono::milliseconds kConnectPollPeriod{10};

// cs/variables/game is subscribed by GameManagerProgram, which saves the values.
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
  bus.subscribe(topics::sys_online(kVisionProgram), [&](const ReceivedMessage& m) {
    game_manager.on_online(kVisionProgram, m.message.is_boolean() && m.message.get<bool>());
  });
}

// The program: the bus, the retained game/state of a previous run and then GameManager with its heartbeat.
class GameManagerProgram {
 public:
  GameManagerProgram(EventLoop& loop, GameManagerOptions options)
      : loop_(loop),
        bus_(loop, std::string(kGameManagerProgram), std::move(options.broker)),
        variables_file_(std::move(options.variables_file)),
        saver_(loop, variables_file_) {}

  // Section 5.4: listen for the retained game/state of a previous run, then wait for the broker.
  void start() {
    previous_subscription_ = bus_.subscribe<msg::GameState>(
        [this](const Delivered<msg::GameState>& m) { previous_state_ = m.message; });
    bus_.connect();
    connect_poll_ = loop_.call_every(kConnectPollPeriod, [this] { wait_for_connection(); });
  }

  // Changes that wait for the save delay are written now.
  void close() {
    saver_.flush();
    bus_.close();
  }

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
    game_manager_.emplace(publish, now_s, previous_state_, load_game_variables_file(variables_file_));
    // Section 5.4: publish the aborted game of a previous run before the retained maze can lead to ready.
    game_manager_->tick(now_s());
    subscribe_inputs(bus_, *game_manager_);
    bus_.subscribe(topics::cs_variables(kGameKey), [this](const ReceivedMessage& m) { on_variables(m.message); });
    loop_.call_every(kHeartbeatPeriod, [this] { game_manager_->tick(now_s()); });
  }

  void on_variables(const Json& message) {
    if (game_manager_->on_variables(message)) {
      saver_.schedule(game_manager_->variables());
    }
  }

  EventLoop& loop_;
  Bus bus_;
  std::filesystem::path variables_file_;
  VariablesSaver saver_;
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
    ondos::control_station::GameManagerProgram program(loop,
                                                       ondos::control_station::parse_game_manager_options(argc, argv));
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
