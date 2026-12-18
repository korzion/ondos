// Comparison test of the Recorder port (CONTRIBUTING, C++ port): the same inputs go to the TypeScript Recorder and
// to this one, and the old output is the golden data. See tests/golden/recorder/README.md for how the golden file
// was made.
//
// What is compared is JSON, not bytes (decided in #325): the keys inside msg come out in another order and a whole
// number that TypeScript writes as 1764849600 is written as 1764849600.0. Every reader of IF-09 takes both, and
// nlohmann's == treats the two numbers as equal.
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "recorder_test_support.h"

namespace ondos::control_station {
namespace {

namespace fs = std::filesystem;

constexpr char kGoldenFile[] = "recorder_ts_output.jsonl";
constexpr std::size_t kSnapshotLineInGolden = 1;     // the retained sys/online/vision, written at the start
constexpr std::size_t kFirstInputLineInGolden = 2;   // the game/state in ready that opened the file

class RecorderComparison : public RecorderTest {};

// The golden file as the TypeScript Recorder wrote it, line by line.
std::vector<Json> golden_lines() {
  std::ifstream input(fs::path(ONDOS_IF09_GOLDEN_DIR) / kGoldenFile, std::ios::binary);
  std::vector<Json> lines;
  for (std::string text; std::getline(input, text);) {
    lines.push_back(Json::parse(text));
  }
  return lines;
}

// The TypeScript Recorder wrote every message it received (the retained snapshot apart), so the messages of the
// golden file after the snapshot are the inputs of its run: a game/state in ready, the lines of E-T15/replay.jsonl as
// they were then, and a game/state in finished. Before them came a retained sys/online/vision message, which is the
// snapshot line. The replay file has changed since (target_cell was added to its topics), so it is not read again.
TEST_F(RecorderComparison, TheLinesAreTheSameJsonAsTheTypeScriptRecorderWrote) {
  const std::vector<Json> golden = golden_lines();
  const Json& golden_header = golden.at(0);
  const Json& golden_snapshot_line = golden.at(kSnapshotLineInGolden);

  settings_.git_commit = golden_header.at("git_commit").get<std::string>();
  make_recorder();
  clock_s_ = golden_header.at("start_time_s").get<double>();
  recorder_->on_message(golden_snapshot_line.at("topic").get<std::string>(), golden_snapshot_line.at("msg"), clock_s_);
  for (std::size_t i = kFirstInputLineInGolden; i < golden.size(); ++i) {
    recorder_->on_message(golden[i].at("topic").get<std::string>(), golden[i].at("msg"),
                          golden[i].at("t_recv_s").get<double>());
  }

  const std::vector<Json> written =
      read_json_lines(recording_path(golden_header.at("game_id").get<std::string>() + ".jsonl"));
  ASSERT_EQ(written.size(), golden.size());
  for (std::size_t i = 0; i < golden.size(); ++i) {
    EXPECT_EQ(written[i], golden[i]) << "line " << i + 1;
  }
}

// The two lines the test relies on: the retained message that was there before the game, and the first live one.
TEST_F(RecorderComparison, TheGoldenFileHasTheShapeTheTestExpects) {
  const std::vector<Json> golden = golden_lines();
  EXPECT_EQ(golden.at(0).at("type"), "header");
  EXPECT_EQ(golden.at(kSnapshotLineInGolden).at("topic"), "sys/online/vision");
  EXPECT_EQ(golden.at(kFirstInputLineInGolden).at("topic"), "game/state");
  EXPECT_EQ(golden.at(kFirstInputLineInGolden).at("msg").at("state"), "ready");
  EXPECT_EQ(golden.back().at("msg").at("state"), "finished");
}

}  // namespace
}  // namespace ondos::control_station
