// ReplayController on the fake broker: the list of recordings, reading a file, and the panel drawn without a window.
// What it shows and sends during a replay is in replay_controller_comparison_test.cpp.
#include "app/replay_controller.h"

#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <random>
#include <string>

#include "cs_app_test_support.h"
#include "headless_imgui.h"

namespace ondos::control_station {
namespace {

constexpr char kFileName[] = "20261204-140500.jsonl";
constexpr char kHeader[] =
    R"({"type":"header","format_version":1,"game_id":"20261204-140500","maze_id":"demo","mode":"ai",)"
    R"("start_time_s":100.0,"git_commit":null})";
constexpr double kStartS = 100.0;
constexpr double kLineGapS = 0.01;
constexpr int kManyLines = 1000;  // more than are read at once

class ReplayControllerTest : public CsAppTest {
 protected:
  ReplayControllerTest() {
    std::filesystem::create_directories(folder_);
    replay_.close();  // the tool is online only while it plays
    run_for(loop_, kSettle);
  }
  ~ReplayControllerTest() override {
    std::error_code ignored;
    std::filesystem::remove_all(folder_, ignored);
  }

  void write_recording(const std::string& name, int warning_count = 2) const {
    std::ofstream file(folder_ / name, std::ios::binary);
    file << kHeader << '\n';
    for (int index = 0; index < warning_count; ++index) {
      const Json line{{"t_recv_s", kStartS + index * kLineGapS},
                      {"topic", "game/warning"},
                      {"msg", {{"kind", "not_moving"}, {"intensity_pct", 50.0}}}};
      file << line.dump() << '\n';
    }
  }

  std::filesystem::path folder_ =
      std::filesystem::temp_directory_path() / ("ondos_replay_panel_" + std::to_string(std::random_device{}()));
  GamePanel game_panel_{app_bus_, sender_, ui_log_};
  TopBar top_bar_{loop_, app_bus_, sender_, ui_log_};
  ReplayController controller_{loop_, app_bus_, game_panel_, top_bar_, folder_};
};

TEST_F(ReplayControllerTest, ListsTheRecordingsNewestFirst) {
  write_recording("20261204-140500.jsonl");
  write_recording("20261205-090000.jsonl");
  write_recording("20261204-140500-2.jsonl");
  write_recording("notes.txt");
  std::filesystem::create_directories(folder_ / "old.jsonl");
  controller_.refresh_files();
  EXPECT_EQ(controller_.files(), (std::vector<std::string>{"20261205-090000.jsonl", "20261204-140500-2.jsonl",
                                                           "20261204-140500.jsonl"}));
}

TEST_F(ReplayControllerTest, WithoutTheFolderTheListIsEmptyAndNothingIsReported) {
  std::filesystem::remove_all(folder_);
  controller_.refresh_files();
  EXPECT_TRUE(controller_.files().empty());
  EXPECT_EQ(controller_.message(), "No recording selected");
}

TEST_F(ReplayControllerTest, ALongRecordingIsReadInPartsBeforePlayWorks) {
  write_recording(kFileName, kManyLines);
  controller_.open(kFileName);
  EXPECT_FALSE(controller_.can_play());
  EXPECT_EQ(controller_.message(), std::string("Loading ") + kFileName);
  run_for(loop_, kSettle);
  EXPECT_TRUE(controller_.can_play());
  EXPECT_EQ(controller_.position_text(), "00:00 / 00:09");
}

TEST_F(ReplayControllerTest, TheFileOpenedLastIsShown) {
  write_recording(kFileName, kManyLines);
  write_recording("20261205-090000.jsonl");
  controller_.open(kFileName);
  controller_.open("20261205-090000.jsonl");
  run_for(loop_, kSettle);
  EXPECT_EQ(controller_.message(), "20261205-090000.jsonl · 0 game states");
  EXPECT_EQ(controller_.position_text(), "00:00 / 00:00");
}

TEST_F(ReplayControllerTest, AFileThatCannotBeReadSaysWhyAndCannotBePlayed) {
  write_recording(kFileName, 0);
  controller_.open(kFileName);
  run_for(loop_, kSettle);
  EXPECT_FALSE(controller_.can_play());
  EXPECT_EQ(controller_.message(), std::string("Cannot read ") + kFileName +
                                       ": the recording has no line that can be played");
  controller_.open("20270101-000000.jsonl");
  EXPECT_EQ(controller_.message().rfind("Cannot read 20270101-000000.jsonl", 0), 0U) << controller_.message();
}

TEST_F(ReplayControllerTest, AnotherFileCannotBeOpenedDuringAReplay) {
  write_recording(kFileName);
  write_recording("20261205-090000.jsonl");
  controller_.open(kFileName);
  run_for(loop_, kSettle);
  controller_.play(1.0);
  controller_.open("20261205-090000.jsonl");
  run_for(loop_, kSettle);
  EXPECT_EQ(published_commands().at(0).at("file"), kFileName);
  EXPECT_EQ(controller_.position_text(), "00:00 / 00:00");
  EXPECT_FALSE(controller_.can_play());
}

TEST_F(ReplayControllerTest, IsDrawnWithAndWithoutARecording) {
  HeadlessImGui imgui;
  const auto draw = [this] {
    ImGui::Begin("Replay");
    controller_.draw();
    ImGui::End();
  };
  imgui.draw_frame(draw);
  write_recording(kFileName);
  controller_.open(kFileName);
  run_for(loop_, kSettle);
  imgui.draw_frame(draw);
  EXPECT_EQ(controller_.controls(), (std::vector<std::string>{"<select>", "<select>", "Play", "Pause", "Stop"}));
}

}  // namespace
}  // namespace ondos::control_station
