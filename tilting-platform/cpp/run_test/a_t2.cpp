// A-T2 Glove control (A-R2): streams game/state (mode="glove", state="playing") while the bridge injects recorded
// GloveData poses, and verifies glove/state, platform/state tracking, safety and tilt bounds.
// See tilting-platform/fixtures/A-T2/README.md.
#include <algorithm>
#include <chrono>
#include <exception>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

#include "a_tests.h"
#include "glove_checks.h"
#include "ondos/bus.h"
#include "ondos/clock.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/generated/topics.h"

namespace ondos::tilting_platform::requirement_tests {
namespace {

using Seconds = std::chrono::duration<double>;

constexpr char kGameManager[] = "game_manager";
constexpr char kPlatformConfigKey[] = "platform";
constexpr Seconds kConnectTimeout{5.0};
constexpr std::chrono::milliseconds kPollPeriod{20};

std::chrono::milliseconds to_ms(Seconds time) { return std::chrono::duration_cast<std::chrono::milliseconds>(time); }

void run_for(EventLoop& loop, Seconds time) {
  const auto delay = std::max(std::chrono::milliseconds{1}, to_ms(time));
  loop.call_after(delay, [&loop] { loop.stop(); });
  loop.run();
}

bool wait_connected(EventLoop& loop, const Bus& bus, Seconds limit) {
  const auto deadline = MonotonicClock::now() + limit;
  while (!bus.is_connected()) {
    if (MonotonicClock::now() >= deadline) {
      return false;
    }
    run_for(loop, kPollPeriod);
  }
  return true;
}

msg::GameState playing_game_state(const std::string& maze_id, double elapsed_s) {
  msg::GameState state;
  state.state = msg::State::kPlaying;
  state.mode = msg::Mode::kGlove;
  state.game_id = std::string(kAT2GameId);
  state.maze_id = maze_id;
  state.elapsed_s = std::max(0.0, elapsed_s);
  state.cell = Cell{0, 0};
  state.distance_to_exit_cells = 1;
  state.progress_pct = 0.0;
  state.result = msg::Result::kNone;
  return state;
}

msg::GameState setup_game_state(const std::string& maze_id) {
  msg::GameState state;
  state.state = msg::State::kSetup;
  state.mode = msg::Mode::kGlove;
  state.game_id = std::nullopt;
  state.maze_id = maze_id;
  state.elapsed_s = 0.0;
  state.cell = Cell{0, 0};
  state.distance_to_exit_cells = 0;
  state.progress_pct = 0.0;
  state.result = msg::Result::kNone;
  return state;
}

void cleanup_game_state(EventLoop& loop, Bus& game_bus, const std::string& maze_id) {
  if (!game_bus.is_connected()) {
    return;
  }
  game_bus.publish(setup_game_state(maze_id));
  run_for(loop, Seconds(kAT2CleanupWaitS));
  game_bus.clear_retained(topics::kGameState);
}

// Publishes game/state at 10 Hz over each fixture step on a single EventLoop, then leaves the platform in setup and
// clears retained game/state.
void stream_a_t2_inputs(const GloveFixture& fixture, const BusOptions& broker,
                        std::vector<GloveStepWindow>& step_windows, std::vector<std::string>& stream_errors) {
  EventLoop loop;
  Bus game_bus(loop, kGameManager, broker);
  const auto game_period = std::max(std::chrono::milliseconds{1}, to_ms(Seconds(1.0 / kAT2GameStateRateHz)));

  try {
    game_bus.connect();
    if (!wait_connected(loop, game_bus, kConnectTimeout)) {
      throw std::runtime_error("failed to connect game_manager bus to MQTT broker");
    }

    const double epoch_s = now_s();
    game_bus.publish(playing_game_state(fixture.maze_id, 0.0));
    const auto timer = loop.call_every(game_period, [&] {
      game_bus.publish(playing_game_state(fixture.maze_id, now_s() - epoch_s));
    });

    for (const GloveStep& step : fixture.steps) {
      const double t_start_s = now_s();
      run_for(loop, Seconds(step.hold_s));
      step_windows.push_back(GloveStepWindow{step, t_start_s, now_s()});
    }
    loop.cancel(timer);
  } catch (const std::exception& exc) {
    stream_errors.push_back(exc.what());
  }

  try {
    cleanup_game_state(loop, game_bus, fixture.maze_id);
  } catch (const std::exception& exc) {
    stream_errors.push_back(std::string("cleanup: ") + exc.what());
  }
  game_bus.close();
}

}  // namespace

void a_t2(TestContext& t, const BusOptions& broker) {
  const Json cfg = t.load_json("glove_data.json");
  const GloveFixtureValidation validation = validate_a_t2_fixture(cfg);
  t.check("glove_data.json fixture is valid", validation.ok, validation.detail);
  if (!validation.ok || !validation.fixture) {
    return;
  }

  t.require_broker();
  const GloveFixture& fixture = *validation.fixture;
  double total_duration_s = kAT2ObserveTailS;
  for (const GloveStep& step : fixture.steps) {
    total_duration_s += step.hold_s;
  }

  std::vector<GloveStepWindow> step_windows;
  std::vector<std::string> stream_errors;
  const std::vector<std::string> watched_topics{
      std::string(topics::kGloveState),
      std::string(topics::kPlatformState),
      topics::variables_spec(kPlatformConfigKey),
  };

  const std::vector<ObservedMessage> observed =
      t.observe(watched_topics, to_ms(Seconds(total_duration_s)),
                [&] { stream_a_t2_inputs(fixture, broker, step_windows, stream_errors); });

  for (const CheckResult& result : evaluate_a_t2(fixture, observed, step_windows, stream_errors)) {
    t.check(result.name, result.ok, result.detail);
  }
}

}  // namespace ondos::tilting_platform::requirement_tests
