// What may be replayed (IF-09) and which file names cs/command replay may give.
#include <gtest/gtest.h>

#include <filesystem>

#include "replay/replay_rules.h"

namespace ondos::control_station {
namespace {

TEST(ReplayRules, TheSpeedsAreThoseOfIf07) {
  for (const double speed : {0.5, 1.0, 2.0}) {
    EXPECT_TRUE(is_replay_speed(speed)) << speed;
  }
  for (const double speed : {0.0, -1.0, 1.5, 3.0}) {
    EXPECT_FALSE(is_replay_speed(speed)) << speed;
  }
}

TEST(ReplayRules, CommandsGameStateOnlineStatesAndRepliesAreNeverReplayed) {
  for (const char* topic : {"game/state", "cs/command", "vision/image", "cs/variables/game", "cs/variables/retired",
                            "sys/online/vision", "sys/reply/vision"}) {
    EXPECT_FALSE(is_replayable(topic)) << topic;
  }
  for (const char* topic : {"vision/ball", "vision/maze", "game/warning", "ai/target_tilt", "platform/state",
                            "cs/variables_spec", "vision/retired_topic"}) {
    EXPECT_TRUE(is_replayable(topic)) << topic;
  }
}

TEST(ReplayRules, APlainRecordingNameIsAFileInTheFolder) {
  const std::filesystem::path folder = "recordings";
  EXPECT_EQ(recording_path(folder, "20261204-140500.jsonl"), folder / "20261204-140500.jsonl");
  EXPECT_EQ(recording_path(folder, "20261204-140500-2.jsonl"), folder / "20261204-140500-2.jsonl");
}

// The name comes from the bus, so its file must stay inside the recordings folder.
TEST(ReplayRules, AnyOtherNameIsRefused) {
  for (const char* name : {"", "../secret.jsonl", "..\\secret.jsonl", "sub/g.jsonl", "sub\\g.jsonl", "/etc/g.jsonl",
                           "C:\\g.jsonl", "C:g.jsonl", ".hidden.jsonl", "..", "g.txt", "g.jsonl.bak"}) {
    EXPECT_FALSE(recording_path("recordings", name).has_value()) << name;
  }
}

}  // namespace
}  // namespace ondos::control_station
