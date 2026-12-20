// VariablesSaver: one delayed write after a burst of changes, and the last changes written at stop (fake EventLoop,
// virtual time).
#include "game_manager/variables_saver.h"

#include <gtest/gtest.h>

#include <chrono>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <system_error>

#include "ondos/fakes/fakes.h"
#include "ondos/json.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

constexpr milliseconds kSliderStep{100};  // a slider sends up to 10 changes per second (IF-07)
constexpr int kSliderMoves = 8;

void run_for(EventLoop& loop, milliseconds duration) {
  loop.call_after(duration, [&loop] { loop.stop(); });
  loop.run();
}

GameVariables with_not_moving_time_s(double not_moving_time_s) {
  GameVariables values = default_game_variables();
  values.not_moving_time_s = not_moving_time_s;
  return values;
}

class VariablesSaverTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fakes::reset();
    folder_ = std::filesystem::temp_directory_path() /
              ("ondos_game_manager_saver_test_" + std::to_string(std::random_device{}()));
    std::filesystem::create_directories(folder_);
  }

  void TearDown() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  [[nodiscard]] std::filesystem::path file() const { return folder_ / "game_manager_config.json"; }

  [[nodiscard]] double saved_not_moving_time_s() const {
    std::ifstream input(file());
    return Json::parse(input)["game"]["not_moving_time_s"].get<double>();
  }

  EventLoop loop_;
  std::filesystem::path folder_;
};

TEST_F(VariablesSaverTest, ManyChangesAreOneDelayedWriteOfTheLastValues) {
  VariablesSaver saver(loop_, file());
  saver.schedule(with_not_moving_time_s(4.0));
  for (int move = 0; move < kSliderMoves; ++move) {
    run_for(loop_, kSliderStep);
    saver.schedule(with_not_moving_time_s(5.0 + move));
    if (move < kSliderMoves - 1) {
      EXPECT_FALSE(std::filesystem::exists(file())) << "written too early after " << move;
    }
  }
  run_for(loop_, kVariablesSaveDelay);
  ASSERT_TRUE(std::filesystem::exists(file()));
  EXPECT_DOUBLE_EQ(saved_not_moving_time_s(), 12.0);

  std::filesystem::remove(file());  // no second write follows for the same changes, not even at stop
  run_for(loop_, 5 * kVariablesSaveDelay);
  saver.flush();
  EXPECT_FALSE(std::filesystem::exists(file()));
}

TEST_F(VariablesSaverTest, ALaterChangeStartsANewDelay) {
  VariablesSaver saver(loop_, file());
  saver.schedule(with_not_moving_time_s(4.0));
  run_for(loop_, kVariablesSaveDelay + kSliderStep);
  EXPECT_DOUBLE_EQ(saved_not_moving_time_s(), 4.0);
  saver.schedule(with_not_moving_time_s(6.0));
  EXPECT_DOUBLE_EQ(saved_not_moving_time_s(), 4.0);
  run_for(loop_, kVariablesSaveDelay + kSliderStep);
  EXPECT_DOUBLE_EQ(saved_not_moving_time_s(), 6.0);
}

TEST_F(VariablesSaverTest, ChangesThatAreNotSavedYetAreSavedAtStop) {
  VariablesSaver saver(loop_, file());
  saver.schedule(with_not_moving_time_s(7.0));
  saver.flush();
  EXPECT_DOUBLE_EQ(saved_not_moving_time_s(), 7.0);
}

TEST_F(VariablesSaverTest, NothingChangedNothingIsWritten) {
  {
    VariablesSaver saver(loop_, file());
    saver.flush();
  }
  EXPECT_FALSE(std::filesystem::exists(file()));
}

TEST_F(VariablesSaverTest, TheSaverWritesWhatIsLeftWhenItIsDestroyed) {
  {
    VariablesSaver saver(loop_, file());
    saver.schedule(with_not_moving_time_s(8.0));
  }
  EXPECT_DOUBLE_EQ(saved_not_moving_time_s(), 8.0);
}

}  // namespace
}  // namespace ondos::control_station
