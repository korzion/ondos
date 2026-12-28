// PretendGameManager publishes game/state at a fixed rate, in the state the test sets (fakes, virtual time, no broker).
#include "fixtures/pretend_game_manager.h"

#include <gtest/gtest.h>

#include <chrono>
#include <stdexcept>
#include <string>
#include <vector>

#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"
#include "tests/platform_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr double kRateHz = 10.0;
constexpr milliseconds kPeriod{100};
constexpr milliseconds kHalfPeriod{50};  // keeps the loop's clock away from the ticks

Json setup_state() {
  return message_fields(msg::GameState{});  // state setup
}

std::vector<std::string> published_states() {
  std::vector<std::string> states;
  for (const auto& published : fakes::published()) {
    if (published.topic == topics::kGameState) {
      states.push_back(published.message.at("state").get<std::string>());
    }
  }
  return states;
}

class PretendGameManagerTest : public ::testing::Test {
 protected:
  void SetUp() override { fakes::reset(); }

  EventLoop loop_;
};

TEST_F(PretendGameManagerTest, PublishesTheStateThatWasSetAtTheRate) {
  PretendGameManager game_manager(loop_, BusOptions{}, setup_state(), kRateHz);
  game_manager.start();
  test_support::run_for(loop_, kHalfPeriod + 2 * kPeriod);
  game_manager.set_state(msg::State::kPaused);
  test_support::run_for(loop_, kPeriod);
  EXPECT_EQ(published_states(), (std::vector<std::string>{"setup", "setup", "paused"}));
}

TEST_F(PretendGameManagerTest, IsOfflineAndSilentAfterItIsDestroyed) {
  {
    PretendGameManager game_manager(loop_, BusOptions{}, setup_state(), kRateHz);
    game_manager.start();
    test_support::run_for(loop_, kHalfPeriod + kPeriod);
  }
  EXPECT_NO_THROW(test_support::run_for(loop_, 3 * kPeriod));
  EXPECT_EQ(published_states().size(), 1U);
  EXPECT_EQ(fakes::retained(topics::sys_online("game_manager")), Json(false));
}

TEST_F(PretendGameManagerTest, RefusesARateWithoutAPeriod) {
  EXPECT_THROW(PretendGameManager(loop_, BusOptions{}, setup_state(), 0.0), std::invalid_argument);
}

}  // namespace
}  // namespace ondos::control_station
