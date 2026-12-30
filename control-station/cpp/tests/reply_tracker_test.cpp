// ReplyTracker (IF-07 "In the Control Station"): "no reply" after the reply timeout, "in progress" after accepted,
// every answering program waited for, and the calibrate_glove exception.
#include "app/reply_tracker.h"

#include <gtest/gtest.h>

#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

using msg::Command;
using msg::ReplyResult;

constexpr double kSentS = 1000.0;
constexpr double kReplyTimeoutS = constants::kCommandReplyTimeoutMs / 1000.0;
constexpr double kJustBeforeTimeoutS = kSentS + kReplyTimeoutS - 0.01;
constexpr double kAfterTimeoutS = kSentS + kReplyTimeoutS + 0.01;
constexpr char kRequestId[] = "cs-1-0";

msg::SysReply reply(ReplyResult result, std::optional<std::string> reason = std::nullopt,
                    const std::string& request_id = kRequestId) {
  msg::SysReply message;
  message.request_id = request_id;
  message.result = result;
  message.reason = std::move(reason);
  return message;
}

class ReplyTrackerTest : public ::testing::Test {
 protected:
  void send(Command cmd) { tracker_.track(kRequestId, cmd, answering_programs(cmd), kSentS); }

  [[nodiscard]] std::string shown() const {
    const TrackedRequest* request = tracker_.find(kRequestId);
    return request == nullptr ? std::string("(unknown)") : describe(*request);
  }

  ReplyTracker tracker_;
};

TEST(AnsweringPrograms, FollowTheActedOnByColumnOfIf07) {
  using Programs = std::vector<std::string_view>;
  EXPECT_EQ(answering_programs(Command::kStart), (Programs{"game_manager"}));
  EXPECT_EQ(answering_programs(Command::kSetMode), (Programs{"game_manager"}));
  EXPECT_EQ(answering_programs(Command::kEStop), (Programs{"game_manager", "bridge"}));
  EXPECT_EQ(answering_programs(Command::kClearEStop), (Programs{"game_manager", "bridge"}));
  EXPECT_EQ(answering_programs(Command::kReadMaze), (Programs{"vision"}));
  EXPECT_EQ(answering_programs(Command::kSetTarget), (Programs{"vision"}));
  EXPECT_EQ(answering_programs(Command::kCalibrateGlove), (Programs{"bridge"}));
  EXPECT_EQ(answering_programs(Command::kReplayStop), (Programs{"replay"}));
  EXPECT_EQ(answering_programs(Command::kReplaySeek), (Programs{"replay"}));
}

TEST_F(ReplyTrackerTest, WaitsBeforeTheFirstReply) {
  send(Command::kStart);
  tracker_.check_timeouts(kJustBeforeTimeoutS);
  EXPECT_EQ(shown(), "game_manager: waiting");
}

TEST_F(ReplyTrackerTest, DoneFromEveryProgramShowsDone) {
  send(Command::kStart);
  tracker_.on_reply("game_manager", reply(ReplyResult::kDone));
  EXPECT_EQ(shown(), "done");
}

// Acceptance of #327: a reply that does not arrive within the reply timeout shows "no reply", and the app stops
// waiting for it.
TEST_F(ReplyTrackerTest, NoFirstReplyWithinTheTimeoutShowsNoReplyAndStopsWaiting) {
  send(Command::kStart);
  tracker_.check_timeouts(kAfterTimeoutS);
  EXPECT_EQ(shown(), "game_manager: no reply");
  EXPECT_FALSE(is_listening(tracker_.find(kRequestId)->replies.at(0).state));

  tracker_.on_reply("game_manager", reply(ReplyResult::kDone));  // too late
  EXPECT_EQ(shown(), "game_manager: no reply");
}

TEST_F(ReplyTrackerTest, AcceptedShowsInProgressWithoutTimeoutUntilTheLastReply) {
  send(Command::kReadMaze);
  tracker_.on_reply("vision", reply(ReplyResult::kAccepted));
  tracker_.check_timeouts(kAfterTimeoutS + 10.0);
  EXPECT_EQ(shown(), "vision: in progress");

  tracker_.on_reply("vision", reply(ReplyResult::kDone));
  EXPECT_EQ(shown(), "done");
}

TEST_F(ReplyTrackerTest, InProgressEndsWhenTheProgramGoesOffline) {
  send(Command::kReadMaze);
  tracker_.on_reply("vision", reply(ReplyResult::kAccepted));
  tracker_.on_online("bridge", false);  // another program
  EXPECT_EQ(shown(), "vision: in progress");

  tracker_.on_online("vision", false);
  EXPECT_EQ(shown(), "vision: went offline");
}

TEST_F(ReplyTrackerTest, RejectedAndFailedShowTheProgramAndItsReason) {
  send(Command::kStart);
  tracker_.on_reply("game_manager", reply(ReplyResult::kRejected, "not allowed in playing"));
  EXPECT_EQ(shown(), "game_manager: rejected (not allowed in playing)");

  const std::string other_id = "cs-1-1";
  tracker_.track(other_id, Command::kCalibrateCamera, answering_programs(Command::kCalibrateCamera), kSentS);
  tracker_.on_reply("vision", reply(ReplyResult::kAccepted, std::nullopt, other_id));
  tracker_.on_reply("vision", reply(ReplyResult::kFailed, "markers hidden", other_id));
  EXPECT_EQ(describe(*tracker_.find(other_id)), "vision: failed (markers hidden)");
}

TEST_F(ReplyTrackerTest, EStopWaitsForGameManagerAndTheBridge) {
  send(Command::kEStop);
  tracker_.on_reply("game_manager", reply(ReplyResult::kDone));
  EXPECT_EQ(shown(), "game_manager: done; bridge: waiting");

  tracker_.check_timeouts(kAfterTimeoutS);
  EXPECT_EQ(shown(), "game_manager: done; bridge: no reply");
}

TEST_F(ReplyTrackerTest, EStopIsDoneOnlyWhenBothAnsweredDone) {
  send(Command::kEStop);
  tracker_.on_reply("bridge", reply(ReplyResult::kAccepted));
  tracker_.on_reply("game_manager", reply(ReplyResult::kDone));
  EXPECT_EQ(shown(), "game_manager: done; bridge: in progress");

  tracker_.on_reply("bridge", reply(ReplyResult::kDone));
  EXPECT_EQ(shown(), "done");
}

TEST_F(ReplyTrackerTest, AcceptedCalibrateGloveShowsCalibrationRequested) {
  send(Command::kCalibrateGlove);
  tracker_.on_reply("bridge", reply(ReplyResult::kAccepted));
  tracker_.on_online("bridge", false);
  EXPECT_EQ(shown(), "bridge: calibration requested");

  tracker_.on_reply("bridge", reply(ReplyResult::kDone));  // the bridge saw the calibration end after all
  EXPECT_EQ(shown(), "done");
}

TEST_F(ReplyTrackerTest, DoneWithANoteShowsTheNote) {
  tracker_.track(kRequestId, std::nullopt, {"bridge"}, kSentS);  // a variable change
  tracker_.on_reply("bridge", reply(ReplyResult::kDone, "max_tilt_deg limited to 15"));
  EXPECT_EQ(shown(), "bridge: done (max_tilt_deg limited to 15)");
}

TEST_F(ReplyTrackerTest, RepliesOfOtherRequestsAndOtherProgramsAreIgnored) {
  send(Command::kStart);
  tracker_.on_reply("game_manager", reply(ReplyResult::kDone, std::nullopt, "cs-1-99"));
  tracker_.on_reply("vision", reply(ReplyResult::kDone));
  EXPECT_EQ(shown(), "game_manager: waiting");
}

TEST_F(ReplyTrackerTest, AForgottenRequestIsGoneAndTheOthersStay) {
  send(Command::kStart);
  tracker_.track("cs-1-1", std::nullopt, {"bridge"}, kSentS);
  tracker_.forget("cs-1-1");
  tracker_.forget("cs-1-2");  // unknown
  EXPECT_EQ(tracker_.find("cs-1-1"), nullptr);
  EXPECT_EQ(shown(), "game_manager: waiting");
}

TEST_F(ReplyTrackerTest, KeepsOnlyTheLatestRequests) {
  send(Command::kStart);
  for (int index = 1; index <= 64; ++index) {
    tracker_.track("cs-1-" + std::to_string(index), Command::kPause, {"game_manager"}, kSentS);
  }
  EXPECT_EQ(tracker_.find(kRequestId), nullptr);
  EXPECT_NE(tracker_.find("cs-1-64"), nullptr);
}

}  // namespace
}  // namespace ondos::control_station
