// The replay commands of cs/command and their replies (IF-07), in listen and in replay mode.
#include <gtest/gtest.h>

#include <chrono>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "ondos/generated/messages.h"
#include "replay/replay_commands.h"
#include "replay_test_support.h"

namespace ondos::control_station {
namespace {

using std::chrono::milliseconds;

class ReplayCommandsTest : public ReplayTest {
 protected:
  void listen() {
    commands_ = std::make_unique<ReplayCommands>(loop_, BusOptions{});
    commands_->listen(folder_);
  }

  // Sends the command as the Control Station does and returns the replies that came back for it.
  std::vector<Json> send(msg::Command cmd, const std::optional<std::string>& file = std::nullopt,
                         const std::optional<double>& position_s = std::nullopt) {
    msg::CsCommand command;
    command.position_s = position_s;
    command.cmd = cmd;
    if (file) {
      command.file = file;
      command.speed = 1.0;
    }
    const std::string request_id = "cs-app-" + std::to_string(++request_count_);
    command.request_id = request_id;
    observer_.publish(command);
    run_for(milliseconds(10));
    std::vector<Json> replies;
    for (const ReceivedMessage& received : received_on(topics::sys_reply("replay"))) {
      if (received.message.at("request_id") == request_id) {
        EXPECT_EQ(received.message.at("cmd"), std::string(msg::to_string(cmd)));
        EXPECT_EQ(received.message.at("writer"), "replay");
        replies.push_back(received.message);
      }
    }
    return replies;
  }

  std::vector<Json> send_seek(double position_s) {
    return send(msg::Command::kReplaySeek, std::nullopt, position_s);
  }

  static void expect_done(const std::vector<Json>& replies) {
    ASSERT_EQ(replies.size(), 1U);
    EXPECT_EQ(replies[0].at("result"), "done") << replies[0];
  }

  static void expect_rejected(const std::vector<Json>& replies, const std::string& reason_part) {
    ASSERT_EQ(replies.size(), 1U);
    EXPECT_EQ(replies[0].at("result"), "rejected");
    EXPECT_NE(replies[0].at("reason").get<std::string>().find(reason_part), std::string::npos) << replies[0];
  }

  std::unique_ptr<ReplayCommands> commands_;
  int request_count_ = 0;
};

TEST_F(ReplayCommandsTest, WaitingForCommandsDoesNotSayReplayIsOnline) {
  listen();
  run_for(milliseconds(1000));
  commands_->close();
  run_for(milliseconds(10));
  EXPECT_TRUE(replay_online_states().empty());
}

TEST_F(ReplayCommandsTest, PlaysAFilePausesResumesAndStopsIt) {
  write_recording({ball_line(0.0), ball_line(1.0), ball_line(20.0)});
  listen();
  expect_done(send(msg::Command::kReplay, kFileName));
  run_for(milliseconds(500));
  expect_done(send(msg::Command::kReplayPause));
  run_for(milliseconds(3000));
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 1U);
  expect_done(send(msg::Command::kReplayPause));  // already paused
  expect_done(send(msg::Command::kReplayResume));
  run_for(milliseconds(2000));
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 2U);
  expect_done(send(msg::Command::kReplayStop));
  EXPECT_FALSE(commands_->is_playing());
  EXPECT_EQ(replay_online_states(), (std::vector<bool>{true, false}));
}

TEST_F(ReplayCommandsTest, OneReplayAtATimeAndANewOneAfterTheEnd) {
  write_recording({ball_line(0.0), ball_line(1.0)});
  listen();
  expect_done(send(msg::Command::kReplay, kFileName));
  expect_rejected(send(msg::Command::kReplay, kFileName), "already playing");
  run_for(milliseconds(3000));
  EXPECT_FALSE(commands_->is_playing());
  expect_done(send(msg::Command::kReplay, kFileName));
  run_for(milliseconds(3000));
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 4U);
}

TEST_F(ReplayCommandsTest, AFileThatCannotBePlayedIsRejectedWithTheReason) {
  write_recording({game_state_line(0.0)}, "nothing.jsonl");
  std::ofstream(folder_ / "damaged.jsonl", std::ios::binary) << "{\"type\":\xFF\xFE\n";
  listen();
  expect_rejected(send(msg::Command::kReplay, "../g.jsonl"), "not a recording file name");
  expect_rejected(send(msg::Command::kReplay, "missing.jsonl"), "cannot open");
  expect_rejected(send(msg::Command::kReplay, "nothing.jsonl"), "no line");
  expect_rejected(send(msg::Command::kReplay, "damaged.jsonl"), "not valid JSON");
  EXPECT_TRUE(replay_online_states().empty());
}

TEST_F(ReplayCommandsTest, WithoutAReplayPauseResumeAndStopAreRejected) {
  listen();
  for (const msg::Command cmd :
       {msg::Command::kReplayPause, msg::Command::kReplayResume, msg::Command::kReplayStop}) {
    expect_rejected(send(cmd), "no replay is playing");
  }
}

TEST_F(ReplayCommandsTest, CommandsOfOtherProgramsGetNoReply) {
  listen();
  EXPECT_TRUE(send(msg::Command::kPause).empty());
  EXPECT_TRUE(send(msg::Command::kEStop).empty());
}

TEST_F(ReplayCommandsTest, WithoutARequestIdTheCommandWorksAndGetsNoReply) {
  write_recording({ball_line(0.0)});
  listen();
  msg::CsCommand command;
  command.cmd = msg::Command::kReplay;
  command.file = kFileName;
  command.speed = 2.0;
  observer_.publish(command);
  run_for(milliseconds(1000));
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 1U);
  EXPECT_TRUE(received_on(topics::sys_reply("replay")).empty());
}

TEST_F(ReplayCommandsTest, TheEndOfAReplayPrintsTheCountOfInvalidLines) {
  write_recording({warning_line(0.0, 101.0), ball_line(0.1)});
  listen();
  ::testing::internal::CaptureStdout();
  expect_done(send(msg::Command::kReplay, kFileName));
  run_for(milliseconds(2000));
  const std::string log = ::testing::internal::GetCapturedStdout();
  EXPECT_NE(log.find("replayed 1 messages, skipped 0 (real writer online), 1 invalid (line 2: "), std::string::npos)
      << log;
}

TEST_F(ReplayCommandsTest, InReplayModeTheFileOfTheCommandLinePlaysAndCanBeStopped) {
  const std::filesystem::path file = write_recording({ball_line(0.0), ball_line(20.0)});
  ReplayCommands commands(loop_, BusOptions{});
  bool is_finished = false;
  commands.play(file, 1.0, [&is_finished] { is_finished = true; });
  run_for(milliseconds(500));
  EXPECT_TRUE(send(msg::Command::kReplay, kFileName).empty());  // a listening tool answers it, not this one
  expect_done(send(msg::Command::kReplayStop));
  EXPECT_TRUE(is_finished);
}

TEST_F(ReplayCommandsTest, WithoutABrokerTheReplayEndsWithTheReasonAndTheToolCanPlayAgain) {
  const std::filesystem::path file = write_recording({ball_line(0.0)});
  fakes::set_broker_up(false);
  ReplayCommands commands(loop_, BusOptions{});
  int finished_count = 0;
  ::testing::internal::CaptureStderr();
  commands.play(file, 1.0, [&finished_count] { ++finished_count; });
  run_for(milliseconds(5100));
  const std::string log = ::testing::internal::GetCapturedStderr();
  EXPECT_NE(log.find("replay ended: no broker at "), std::string::npos) << log;
  EXPECT_EQ(finished_count, 1);
  EXPECT_FALSE(commands.is_playing());
  EXPECT_TRUE(commands.failure().has_value());

  fakes::set_broker_up(true);
  commands.play(file, 1.0, {});
  run_for(milliseconds(1000));
  EXPECT_FALSE(commands.failure().has_value());
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 1U);
}

TEST_F(ReplayCommandsTest, CloseEndsARunningReplay) {
  write_recording({ball_line(0.0), ball_line(20.0)});
  listen();
  expect_done(send(msg::Command::kReplay, kFileName));
  commands_->close();
  run_for(milliseconds(10));
  EXPECT_FALSE(commands_->is_playing());
  EXPECT_EQ(replay_online_states(), (std::vector<bool>{true, false}));
}

TEST_F(ReplayCommandsTest, ASeekIsAcceptedAndDoneWhenTheReplayIsThere) {
  write_recording({ball_line(0.0), ball_line(5.0), ball_line(20.0)});
  listen();
  expect_done(send(msg::Command::kReplay, kFileName));
  run_for(milliseconds(500));
  const std::vector<Json> replies = send_seek(4.5);
  ASSERT_EQ(replies.size(), 2U);
  EXPECT_EQ(replies[0].at("result"), "accepted");
  EXPECT_EQ(replies[1].at("result"), "done");
  run_for(milliseconds(600));
  EXPECT_EQ(received_on(topics::kVisionBall).size(), 2U);
}

TEST_F(ReplayCommandsTest, ASeekWithoutAReplayOrDuringAnotherOneIsRejected) {
  write_recording({ball_line(0.0), ball_line(20.0)});
  listen();
  expect_rejected(send_seek(1.0), "no replay is playing");
  expect_done(send(msg::Command::kReplay, kFileName));
  const std::vector<Json> waiting = send_seek(5.0);  // the replay starts 0.3 s later, so this one is still open
  ASSERT_EQ(waiting.size(), 1U);
  EXPECT_EQ(waiting[0].at("result"), "accepted");
  expect_rejected(send_seek(6.0), "still going to another position");
}

TEST_F(ReplayCommandsTest, ASeekThatIsStoppedFails) {
  write_recording({ball_line(0.0), ball_line(20.0)});
  listen();
  expect_done(send(msg::Command::kReplay, kFileName));
  ASSERT_EQ(send_seek(5.0).size(), 1U);
  expect_done(send(msg::Command::kReplayStop));
  std::vector<std::string> results;
  for (const ReceivedMessage& received : received_on(topics::sys_reply("replay"))) {
    if (received.message.at("cmd") == "replay_seek") {
      results.push_back(received.message.at("result"));
    }
  }
  EXPECT_EQ(results, (std::vector<std::string>{"accepted", "failed"}));
}

}  // namespace
}  // namespace ondos::control_station
