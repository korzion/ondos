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
  int seek_count_ = 0;  // calls of on_seek
  ReplayController controller_{loop_, app_bus_, game_panel_, top_bar_, folder_, [this] { ++seek_count_; }};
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
  EXPECT_EQ(controller_.controls(),
            (std::vector<std::string>{"<select>", "<select>", "Play", "Pause", "Stop", "<timeline>"}));
}

// A 10 s recording and the replay tool played by the test.
class ReplayTimelineTest : public ReplayControllerTest {
 protected:
  static constexpr int kLines = 1001;  // 10 s

  ReplayTimelineTest() {
    write_recording(kFileName, kLines);
    controller_.open(kFileName);
    run_for(loop_, std::chrono::milliseconds{100});
  }

  void start_replay(double speed = 1.0) {
    controller_.play(speed);
    replay_.connect();
    run_for(loop_, std::chrono::milliseconds{10});
  }

  static std::vector<Json> seeks() {
    std::vector<Json> found;
    for (const Json& command : published_commands()) {
      if (command.at("cmd") == "replay_seek") {
        found.push_back(command);
      }
    }
    return found;
  }

  void answer(msg::ReplyResult result, std::optional<std::string> reason = std::nullopt) {
    msg::SysReply reply;
    reply.request_id = seeks().back().at("request_id").get<std::string>();
    reply.cmd = msg::Command::kReplaySeek;
    reply.result = result;
    reply.reason = std::move(reason);
    replay_.publish(topics::sys_reply("replay"), message_fields(reply));
    run_for(loop_, std::chrono::milliseconds{1});
  }
};

TEST_F(ReplayTimelineTest, ASeekDuringAReplayMovesTheClockWhenTheToolIsThere) {
  start_replay(2.0);
  controller_.seek(6.0);
  ASSERT_EQ(seeks().size(), 1U);
  EXPECT_DOUBLE_EQ(seeks()[0].at("position_s").get<double>(), 6.0);
  EXPECT_FALSE(controller_.can_seek());  // one at a time
  EXPECT_EQ(controller_.position_text(), "00:06 / 00:10");
  EXPECT_EQ(seek_count_, 0);
  answer(msg::ReplyResult::kAccepted);
  EXPECT_EQ(seek_count_, 1);  // before the messages of the new position
  run_for(loop_, std::chrono::milliseconds{3000});  // a long recording: the clock waits
  EXPECT_EQ(controller_.position_text(), "00:06 / 00:10");
  answer(msg::ReplyResult::kDone);
  EXPECT_TRUE(controller_.can_seek());
  run_for(loop_, std::chrono::milliseconds{1000});
  EXPECT_EQ(controller_.position_text(), "00:08 / 00:10");
}

TEST_F(ReplayTimelineTest, APausedReplayStaysAtTheNewPositionUntilPlay) {
  start_replay();
  controller_.pause();
  controller_.seek(4.0);
  answer(msg::ReplyResult::kAccepted);
  answer(msg::ReplyResult::kDone);
  run_for(loop_, std::chrono::milliseconds{2000});
  EXPECT_EQ(controller_.position_text(), "00:04 / 00:10");
  controller_.play(1.0);
  run_for(loop_, std::chrono::milliseconds{1100});
  EXPECT_EQ(controller_.position_text(), "00:05 / 00:10");
}

TEST_F(ReplayTimelineTest, ARefusedOrUnansweredSeekKeepsTheOldPosition) {
  start_replay();
  controller_.seek(8.0);
  answer(msg::ReplyResult::kRejected, "still going to another position");
  EXPECT_EQ(seek_count_, 0);
  EXPECT_EQ(controller_.position_text(), "00:00 / 00:10");
  EXPECT_TRUE(controller_.can_seek());
  controller_.seek(8.0);
  run_for(loop_, std::chrono::milliseconds{1500});
  EXPECT_EQ(controller_.message(), "The replay tool did not answer: the position did not change");
  EXPECT_EQ(controller_.position_text(), "00:01 / 00:10");
}

TEST_F(ReplayTimelineTest, AReplyToAnOlderSeekIsIgnored) {
  start_replay();
  controller_.seek(8.0);
  run_for(loop_, std::chrono::milliseconds{1500});  // no answer in time
  const std::string old_request_id = seeks().back().at("request_id").get<std::string>();
  controller_.seek(3.0);
  msg::SysReply late;
  late.request_id = old_request_id;
  late.cmd = msg::Command::kReplaySeek;
  late.result = msg::ReplyResult::kDone;
  replay_.publish(topics::sys_reply("replay"), message_fields(late));
  run_for(loop_, kSettle);
  EXPECT_FALSE(controller_.can_seek());  // still waits for its own answer
  answer(msg::ReplyResult::kAccepted);
  answer(msg::ReplyResult::kDone);
  EXPECT_TRUE(controller_.can_seek());
  EXPECT_EQ(controller_.position_text(), "00:03 / 00:10");
}

TEST_F(ReplayTimelineTest, AnAcceptedSeekWithoutDoneIsGivenUp) {
  start_replay();
  controller_.pause();
  controller_.seek(8.0);
  answer(msg::ReplyResult::kAccepted);
  run_for(loop_, std::chrono::milliseconds{29000});
  EXPECT_FALSE(controller_.can_seek());
  run_for(loop_, std::chrono::milliseconds{1500});
  EXPECT_TRUE(controller_.can_seek());
  EXPECT_EQ(controller_.message(), "The replay tool did not reach the position: press Stop and play again");
}

TEST_F(ReplayTimelineTest, ALostBusEndsTheReplayInThePanelAndPlayWorksAfterwards) {
  start_replay();
  run_for(loop_, std::chrono::milliseconds{3600});
  fakes::set_broker_up(false);
  EXPECT_FALSE(controller_.can_pause());  // before the app has noticed: no command would be sent
  EXPECT_FALSE(controller_.can_seek());
  controller_.on_bus_lost();
  EXPECT_EQ(controller_.position_text(), "00:03 / 00:10");
  EXPECT_FALSE(controller_.can_stop());
  // A restarted broker has no sys/online/replay when the recording ended meanwhile, so nothing more comes.
  EXPECT_TRUE(controller_.can_play());
}

TEST_F(ReplayTimelineTest, AfterALostBusAReplayThatStillPlaysCanBeStopped) {
  start_replay();
  fakes::set_broker_up(false);
  controller_.on_bus_lost();
  fakes::set_broker_up(true);
  run_for(loop_, std::chrono::milliseconds{3000});
  EXPECT_FALSE(controller_.can_play());
  ASSERT_TRUE(controller_.can_stop());
  controller_.stop();
  EXPECT_EQ(published_commands().back().at("cmd"), "replay_stop");
}

TEST_F(ReplayTimelineTest, AStopWithoutTheToolDoesNotEndAReplayStartedLater) {
  controller_.play(1.0);
  controller_.stop();
  run_for(loop_, std::chrono::milliseconds{6000});
  const std::size_t command_count = published_commands().size();
  replay_.connect();  // from the command line
  run_for(loop_, kSettle);
  EXPECT_EQ(published_commands().size(), command_count);
}

TEST_F(ReplayTimelineTest, APositionChosenBeforePlayIsWhereTheNextReplayStartsOnly) {
  controller_.seek(5.0);
  EXPECT_EQ(controller_.position_text(), "00:05 / 00:10");
  EXPECT_TRUE(seeks().empty());
  start_replay();
  ASSERT_EQ(seeks().size(), 1U);
  EXPECT_DOUBLE_EQ(seeks()[0].at("position_s").get<double>(), 5.0);
  answer(msg::ReplyResult::kAccepted);
  answer(msg::ReplyResult::kDone);
  run_for(loop_, std::chrono::milliseconds{1100});
  EXPECT_EQ(controller_.position_text(), "00:06 / 00:10");
  controller_.stop();
  replay_.close();
  run_for(loop_, kSettle);
  start_replay();
  EXPECT_EQ(seeks().size(), 1U);
  EXPECT_EQ(controller_.position_text(), "00:00 / 00:10");
}

TEST_F(ReplayTimelineTest, WithoutARecordingOrOutsideItsEndsThePositionStaysInside) {
  controller_.seek(99.0);
  EXPECT_EQ(controller_.position_text(), "00:10 / 00:10");
  controller_.seek(-1.0);
  EXPECT_EQ(controller_.position_text(), "00:00 / 00:10");
  controller_.open("20270101-000000.jsonl");
  EXPECT_FALSE(controller_.can_seek());
}

TEST_F(ReplayTimelineTest, DraggingShowsThePositionAndSendsItWhenTheMouseIsReleased) {
  start_replay();
  HeadlessImGui imgui;
  ImVec2 timeline_min;
  ImVec2 timeline_max;
  const auto frame = [&] {
    imgui.draw_frame([&] {
      ImGui::SetNextWindowPos({0.0F, 0.0F});
      ImGui::SetNextWindowSize({1000.0F, 300.0F});
      ImGui::Begin("Replay");
      controller_.draw();
      const float line_height = ImGui::GetTextLineHeightWithSpacing();
      timeline_max = {ImGui::GetWindowPos().x + ImGui::GetWindowContentRegionMax().x,
                      ImGui::GetCursorScreenPos().y - line_height};  // above the recorded state
      timeline_min = {0.0F, timeline_max.y - line_height};
      ImGui::End();
    });
  };
  frame();
  frame();
  ImGuiIO& io = ImGui::GetIO();
  const float y = (timeline_min.y + timeline_max.y) / 2.0F;
  io.AddMousePosEvent(timeline_max.x - 200.0F, y);
  frame();
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, true);
  frame();
  frame();
  EXPECT_NE(controller_.position_text(), "00:00 / 00:10");
  io.AddMousePosEvent(timeline_max.x + 50.0F, y + 100.0F);  // the mouse may leave the bar
  frame();
  EXPECT_EQ(controller_.position_text(), "00:10 / 00:10");
  EXPECT_TRUE(seeks().empty());
  io.AddMouseButtonEvent(ImGuiMouseButton_Left, false);
  frame();
  ASSERT_EQ(seeks().size(), 1U);
  EXPECT_DOUBLE_EQ(seeks()[0].at("position_s").get<double>(), 10.0);
}

}  // namespace
}  // namespace ondos::control_station
