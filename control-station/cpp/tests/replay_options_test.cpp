// The command line of the replay program.
#include <gtest/gtest.h>

#include <stdexcept>
#include <string>
#include <vector>

#include "replay/replay_options.h"

namespace ondos::control_station {
namespace {

TEST(ReplayOptions, WithoutArgumentsItListensOnTheStationBroker) {
  const ReplayOptions options = parse_replay_options({});
  EXPECT_EQ(options.mode, ReplayMode::kListen);
  EXPECT_EQ(options.recordings, "recordings");
  EXPECT_TRUE(options.bus.host.empty());
  EXPECT_EQ(options.bus.port, 0);
}

TEST(ReplayOptions, TheCommandLinesOfThePythonToolWork) {
  const ReplayOptions replay =
      parse_replay_options({"--host", "127.0.0.1", "--port", "1884", "replay", "a/g.jsonl", "--speed", "2"});
  EXPECT_EQ(replay.mode, ReplayMode::kReplay);
  EXPECT_EQ(replay.file, "a/g.jsonl");
  EXPECT_EQ(replay.speed, 2.0);
  EXPECT_EQ(replay.bus.host, "127.0.0.1");
  EXPECT_EQ(replay.bus.port, 1884);

  const ReplayOptions fixture = parse_replay_options({"fixture", "input.jsonl"});
  EXPECT_EQ(fixture.mode, ReplayMode::kFixture);
  EXPECT_EQ(fixture.file, "input.jsonl");

  const ReplayOptions listen = parse_replay_options({"listen", "--recordings", "games"});
  EXPECT_EQ(listen.mode, ReplayMode::kListen);
  EXPECT_EQ(listen.recordings, "games");
}

TEST(ReplayOptions, AnOptionBeforeTheModeIsCheckedAgainstThatMode) {
  const ReplayOptions replay = parse_replay_options({"--speed", "2", "replay", "g.jsonl"});
  EXPECT_EQ(replay.mode, ReplayMode::kReplay);
  EXPECT_EQ(replay.speed, 2.0);
  EXPECT_EQ(parse_replay_options({"--recordings", "games", "listen"}).recordings, "games");
  EXPECT_THROW(parse_replay_options({"--recordings", "games", "replay", "g.jsonl"}), std::invalid_argument);
  EXPECT_THROW(parse_replay_options({"--speed", "2", "fixture", "g.jsonl"}), std::invalid_argument);
  EXPECT_THROW(parse_replay_options({"--speed", "2", "listen"}), std::invalid_argument);
  EXPECT_THROW(parse_replay_options({"--speed", "2"}), std::invalid_argument);  // without a mode it listens
}

TEST(ReplayOptions, AnythingElseIsAUsageError) {
  const std::vector<std::vector<std::string>> command_lines = {
      {"play"},
      {"replay"},
      {"fixture"},
      {"replay", "a", "b"},
      {"listen", "a"},
      {"replay", "a", "--speed", "3"},
      {"replay", "a", "--speed", "fast"},
      {"replay", "a", "--speed"},
      {"fixture", "a", "--speed", "1"},
      {"replay", "a", "--recordings", "b"},
      {"--port", "1884x"},
      {"--port", "0"},
      {"--unknown", "1"},
  };
  for (const auto& command_line : command_lines) {
    EXPECT_THROW(parse_replay_options(command_line), std::invalid_argument) << ::testing::PrintToString(command_line);
  }
}

}  // namespace
}  // namespace ondos::control_station
