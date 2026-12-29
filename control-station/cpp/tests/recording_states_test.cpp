// RecordingStatesReader and game_state_at: the ends of the replay position are the lines the replay tool plays, a
// damaged line is left out as the tool does, and the recorded state is the last one before the position.
#include "app/recording_states.h"

#include <gtest/gtest.h>

#include <fstream>
#include <stdexcept>
#include <string>

#include "cs_app_test_support.h"

namespace ondos::control_station {
namespace {

constexpr char kHeader[] =
    R"({"type":"header","format_version":1,"game_id":"20261204-140500","maze_id":"demo","mode":"ai",)"
    R"("start_time_s":100.0,"git_commit":null})";
constexpr char kWarningAt101[] =
    R"({"t_recv_s":101.0,"topic":"game/warning","msg":{"kind":"not_moving","intensity_pct":50.0}})";
constexpr char kWarningAt104[] =
    R"({"t_recv_s":104.0,"topic":"game/warning","msg":{"kind":"not_moving","intensity_pct":50.0}})";
constexpr char kPlayingAt102[] =
    R"({"t_recv_s":102.0,"topic":"game/state","msg":{"state":"playing","mode":"ai","elapsed_s":1.5,)"
    R"("progress_pct":25.0,"result":"none"}})";
constexpr char kFinishedAt105[] =
    R"({"t_recv_s":105.0,"topic":"game/state","msg":{"state":"finished","mode":"ai","elapsed_s":4.5,)"
    R"("progress_pct":100.0,"result":"completed"}})";
constexpr char kOnlineAt100[] = R"({"t_recv_s":100.0,"topic":"sys/online/vision","msg":true})";
constexpr std::size_t kAllLines = 1000;

class RecordingStatesTest : public ::testing::Test {
 protected:
  void write(const std::vector<std::string>& lines) {
    std::ofstream file(file_.path(), std::ios::binary);
    for (const std::string& line : lines) {
      file << line << '\n';
    }
  }

  RecordingStates read() {
    RecordingStatesReader reader(file_.path());
    EXPECT_TRUE(reader.read_some(kAllLines));
    return reader.states();
  }

  TemporaryFile file_{"recording.jsonl"};
};

TEST_F(RecordingStatesTest, StartsAndEndsWithTheLinesTheToolPlays) {
  write({kHeader, kOnlineAt100, kWarningAt101, kPlayingAt102, kWarningAt104, kFinishedAt105});
  const RecordingStates states = read();
  EXPECT_DOUBLE_EQ(states.start_t_recv_s, 101.0);
  EXPECT_DOUBLE_EQ(states.end_t_recv_s, 104.0);
  ASSERT_EQ(states.game_states.size(), 2U);
  EXPECT_EQ(states.game_states[0].state, msg::State::kPlaying);
  EXPECT_EQ(states.game_states[0].mode, msg::Mode::kAi);
  EXPECT_DOUBLE_EQ(states.game_states[0].elapsed_s, 1.5);
  EXPECT_DOUBLE_EQ(states.game_states[0].progress_pct, 25.0);
  EXPECT_EQ(states.game_states[1].result, msg::Result::kCompleted);
}

TEST_F(RecordingStatesTest, ADamagedLineIsLeftOut) {
  write({kHeader, kWarningAt101, R"({"t_recv_s":103.0,"topic":)", kWarningAt104});
  const RecordingStates states = read();
  EXPECT_DOUBLE_EQ(states.start_t_recv_s, 101.0);
  EXPECT_DOUBLE_EQ(states.end_t_recv_s, 104.0);
}

TEST_F(RecordingStatesTest, AGameStateWithoutAShownFieldIsLeftOut) {
  write({kHeader, kWarningAt101, R"({"t_recv_s":102.0,"topic":"game/state","msg":{"state":"playing"}})"});
  EXPECT_TRUE(read().game_states.empty());
}

TEST_F(RecordingStatesTest, IsReadAPartAtATime) {
  write({kHeader, kWarningAt101, kPlayingAt102, kWarningAt104});
  RecordingStatesReader reader(file_.path());
  EXPECT_FALSE(reader.read_some(2));
  EXPECT_TRUE(reader.read_some(2));
  EXPECT_DOUBLE_EQ(reader.states().end_t_recv_s, 104.0);
}

TEST_F(RecordingStatesTest, WithoutAPlayableLineItIsNoRecordingToReplay) {
  write({kHeader, kOnlineAt100, kPlayingAt102});
  RecordingStatesReader reader(file_.path());
  EXPECT_THROW(reader.read_some(kAllLines), std::runtime_error);
}

TEST_F(RecordingStatesTest, AFileWithoutAHeaderIsRefused) {
  write({kWarningAt101});
  EXPECT_THROW(RecordingStatesReader{file_.path()}, std::runtime_error);
}

TEST(GameStateAt, IsTheLastStateReceivedUntilThen) {
  std::vector<RecordedGameState> states(3);
  states[0].t_recv_s = 10.0;
  states[1].t_recv_s = 20.0;
  states[2].t_recv_s = 30.0;
  EXPECT_FALSE(game_state_at(states, 9.9).has_value());
  EXPECT_DOUBLE_EQ(game_state_at(states, 10.0)->t_recv_s, 10.0);
  EXPECT_DOUBLE_EQ(game_state_at(states, 29.9)->t_recv_s, 20.0);
  EXPECT_DOUBLE_EQ(game_state_at(states, 99.0)->t_recv_s, 30.0);
  EXPECT_FALSE(game_state_at({}, 10.0).has_value());
}

}  // namespace
}  // namespace ondos::control_station
