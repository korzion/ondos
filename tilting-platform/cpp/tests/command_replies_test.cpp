// CommandReplies on its own: the loop has virtual time, and the test says what the platform and the glove report.
#include <gtest/gtest.h>

#include <chrono>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "bridge_fixture.h"
#include "command_replies.h"
#include "ondos/fakes/fakes.h"
#include "ondos/generated/topics.h"

namespace ondos::bridge {
namespace {

using std::chrono::milliseconds;
using msg::Command;
using msg::ReplyResult;

constexpr milliseconds kLongerThanMinReportDelay{150};
constexpr milliseconds kShorterThanMinReportDelay{50};
constexpr milliseconds kJustBeforeTimeout{constants::kEStopConfirmTimeoutMs - 1};
constexpr milliseconds kJustAfterTimeout{2};

class CommandRepliesTest : public ::testing::Test {
 protected:
  void SetUp() override {
    fakes::reset();
    replies_ = std::make_unique<CommandReplies>(loop_, [this](const msg::SysReply& reply) { sent_.push_back(reply); });
  }

  void run_for(milliseconds duration) { bridge::run_for(loop_, duration); }

  EventLoop loop_;
  std::vector<msg::SysReply> sent_;
  std::unique_ptr<CommandReplies> replies_;  // last: destroyed first, it cancels its timers in the loop
};

// ---- the four replies

TEST_F(CommandRepliesTest, EachResultIsSentWithTheRequestIdTheCommandAndTheReason) {
  replies_->accepted("r1", Command::kEStop);
  replies_->rejected("r2", Command::kClearEStop, "no port");
  replies_->done("r3", Command::kCalibrateGlove, "a note");
  replies_->failed("r4", Command::kEStop, "no report");
  ASSERT_EQ(sent_.size(), 4U);
  EXPECT_EQ(sent_[0].request_id, "r1");
  EXPECT_EQ(sent_[0].cmd, Command::kEStop);
  EXPECT_EQ(sent_[0].result, ReplyResult::kAccepted);
  EXPECT_FALSE(sent_[0].reason.has_value());
  EXPECT_EQ(sent_[1].result, ReplyResult::kRejected);
  EXPECT_EQ(sent_[1].reason, "no port");
  EXPECT_EQ(sent_[2].result, ReplyResult::kDone);
  EXPECT_EQ(sent_[2].reason, "a note");
  EXPECT_EQ(sent_[3].result, ReplyResult::kFailed);
  EXPECT_EQ(sent_[3].reason, "no report");
}

TEST_F(CommandRepliesTest, AReplyToCsVariablesHasNoCommand) {
  replies_->done("r1", std::nullopt);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_FALSE(sent_[0].cmd.has_value());
}

// ---- e_stop and clear_e_stop

TEST_F(CommandRepliesTest, AnEStopIsDoneWhenAnOldEnoughReportHasIsEStopTrue) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(kLongerThanMinReportDelay);
  EXPECT_TRUE(sent_.empty());
  replies_->report_e_stop_state(true);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].request_id, "r1");
  EXPECT_EQ(sent_[0].cmd, Command::kEStop);
  EXPECT_EQ(sent_[0].result, ReplyResult::kDone);
  EXPECT_FALSE(sent_[0].reason.has_value());
}

TEST_F(CommandRepliesTest, AClearEStopIsDoneWhenAnOldEnoughReportHasIsEStopFalse) {
  replies_->wait_for_e_stop("r1", Command::kClearEStop, false);
  run_for(kLongerThanMinReportDelay);
  replies_->report_e_stop_state(false);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].cmd, Command::kClearEStop);
  EXPECT_EQ(sent_[0].result, ReplyResult::kDone);
}

TEST_F(CommandRepliesTest, ATooEarlyReportDoesNotCount) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(kShorterThanMinReportDelay);
  replies_->report_e_stop_state(true);
  EXPECT_TRUE(sent_.empty());
  run_for(kLongerThanMinReportDelay);
  replies_->report_e_stop_state(true);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].result, ReplyResult::kDone);
}

TEST_F(CommandRepliesTest, WithoutAReportItFailsAfterTheTimeoutFromTheCommand) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(kJustBeforeTimeout);
  EXPECT_TRUE(sent_.empty());
  run_for(kJustAfterTimeout);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].result, ReplyResult::kFailed);
  EXPECT_EQ(sent_[0].cmd, Command::kEStop);
  EXPECT_EQ(sent_[0].reason, "no report from the platform");
}

TEST_F(CommandRepliesTest, AClearEStopThatTheReportsContradictSaysThePlatformStillReportsTheEStop) {
  replies_->wait_for_e_stop("r1", Command::kClearEStop, false);
  run_for(kLongerThanMinReportDelay);
  replies_->report_e_stop_state(true);
  EXPECT_TRUE(sent_.empty());
  run_for(kJustBeforeTimeout);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].result, ReplyResult::kFailed);
  EXPECT_EQ(sent_[0].reason, "the platform still reports the E-stop");
}

TEST_F(CommandRepliesTest, AnEStopThatTheReportsContradictSaysThePlatformDoesNotReportTheEStop) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(kLongerThanMinReportDelay);
  replies_->report_e_stop_state(false);
  run_for(kJustBeforeTimeout);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].reason, "the platform does not report the E-stop");
}

TEST_F(CommandRepliesTest, AReportThatIsTooEarlyIsNotAReasonEither) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(kShorterThanMinReportDelay);
  replies_->report_e_stop_state(false);
  run_for(kJustBeforeTimeout);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].reason, "no report from the platform");
}

TEST_F(CommandRepliesTest, SeveralWaitsAreAnsweredOneByOneAndEachHasItsOwnTimeout) {
  replies_->wait_for_e_stop("early", Command::kEStop, true);
  replies_->wait_for_e_stop("clear", Command::kClearEStop, false);
  run_for(milliseconds(500));
  replies_->wait_for_e_stop("late", Command::kEStop, true);
  run_for(kLongerThanMinReportDelay);  // "late" is 150 ms old, the others 650 ms

  replies_->report_e_stop_state(true);  // fits "early" and "late", contradicts "clear"
  ASSERT_EQ(sent_.size(), 2U);
  EXPECT_EQ(sent_[0].request_id, "early");
  EXPECT_EQ(sent_[0].result, ReplyResult::kDone);
  EXPECT_EQ(sent_[1].request_id, "late");
  EXPECT_EQ(sent_[1].result, ReplyResult::kDone);

  run_for(milliseconds(500));  // 1150 ms after the commands of "clear"
  ASSERT_EQ(sent_.size(), 3U);
  EXPECT_EQ(sent_[2].request_id, "clear");
  EXPECT_EQ(sent_[2].result, ReplyResult::kFailed);
  EXPECT_EQ(sent_[2].reason, "the platform still reports the E-stop");
}

TEST_F(CommandRepliesTest, AWaitThatIsDoneHasNoTimeoutAndAnotherWaitIsNotAffected) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(milliseconds(500));
  replies_->wait_for_e_stop("r2", Command::kEStop, true);
  run_for(kShorterThanMinReportDelay);
  replies_->report_e_stop_state(true);
  ASSERT_EQ(sent_.size(), 1U);  // only r1 was old enough
  EXPECT_EQ(sent_[0].request_id, "r1");
  run_for(milliseconds(5000));
  ASSERT_EQ(sent_.size(), 2U);  // r2 fails on its own, r1 is silent
  EXPECT_EQ(sent_[1].request_id, "r2");
  EXPECT_EQ(sent_[1].result, ReplyResult::kFailed);
}

TEST_F(CommandRepliesTest, NothingIsSentAfterTheLastReply) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  run_for(kLongerThanMinReportDelay);
  replies_->report_e_stop_state(true);
  replies_->report_e_stop_state(true);
  replies_->report_e_stop_state(false);
  run_for(milliseconds(5000));
  EXPECT_EQ(sent_.size(), 1U);

  replies_->wait_for_e_stop("r2", Command::kEStop, true);
  run_for(milliseconds(5000));
  EXPECT_EQ(sent_.size(), 2U);  // failed
  replies_->report_e_stop_state(true);
  run_for(milliseconds(5000));
  EXPECT_EQ(sent_.size(), 2U);
}

TEST_F(CommandRepliesTest, WithoutARequestIdNothingIsSent) {
  replies_->accepted("", Command::kEStop);
  replies_->rejected("", Command::kEStop, "no port");
  replies_->done("", std::nullopt);
  replies_->failed("", Command::kEStop, "no report");
  replies_->wait_for_e_stop("", Command::kEStop, true);
  replies_->wait_for_e_stop("", Command::kClearEStop, false);
  replies_->wait_for_glove_calibration("");
  run_for(milliseconds(5000));
  replies_->report_e_stop_state(true);
  replies_->report_glove_calibrated(false);
  replies_->wait_for_glove_calibration("");
  replies_->report_glove_calibrated(true);
  EXPECT_TRUE(sent_.empty());
}

TEST_F(CommandRepliesTest, TheDestructorCancelsTheOpenWaits) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  replies_->wait_for_e_stop("r2", Command::kClearEStop, false);
  replies_.reset();
  run_for(milliseconds(5000));  // a timer that was not cancelled would run a handler of the deleted object
  EXPECT_TRUE(sent_.empty());
}

TEST_F(CommandRepliesTest, CancelWaitsForgetsTheOpenWaitsWithoutAReply) {
  replies_->wait_for_e_stop("r1", Command::kEStop, true);
  replies_->report_glove_calibrated(false);
  replies_->wait_for_glove_calibration("r2");
  replies_->cancel_waits();
  run_for(kLongerThanMinReportDelay);
  replies_->report_e_stop_state(true);
  replies_->report_glove_calibrated(true);
  run_for(milliseconds(5000));
  EXPECT_TRUE(sent_.empty());
}

// ---- calibrate_glove

TEST_F(CommandRepliesTest, ACalibrationIsDoneWhenTheGloveReportsCalibratedAfterAnUncalibratedReport) {
  replies_->report_glove_calibrated(false);
  replies_->wait_for_glove_calibration("r1");
  replies_->report_glove_calibrated(false);
  EXPECT_TRUE(sent_.empty());
  replies_->report_glove_calibrated(true);
  ASSERT_EQ(sent_.size(), 1U);
  EXPECT_EQ(sent_[0].request_id, "r1");
  EXPECT_EQ(sent_[0].cmd, Command::kCalibrateGlove);
  EXPECT_EQ(sent_[0].result, ReplyResult::kDone);
  replies_->report_glove_calibrated(true);
  EXPECT_EQ(sent_.size(), 1U);
}

TEST_F(CommandRepliesTest, ACalibrationOfACalibratedOrUnknownGloveWaitsForNothing) {
  replies_->wait_for_glove_calibration("unknown");
  replies_->report_glove_calibrated(true);
  replies_->wait_for_glove_calibration("calibrated");
  replies_->report_glove_calibrated(true);
  run_for(milliseconds(5000));
  EXPECT_TRUE(sent_.empty());
}

TEST_F(CommandRepliesTest, ACalibrationNeverFailsAndSeveralWaitsAreAllDone) {
  replies_->report_glove_calibrated(false);
  replies_->wait_for_glove_calibration("r1");
  replies_->wait_for_glove_calibration("r2");
  run_for(milliseconds(60000));
  EXPECT_TRUE(sent_.empty());
  replies_->report_glove_calibrated(true);
  ASSERT_EQ(sent_.size(), 2U);
  EXPECT_EQ(sent_[0].request_id, "r1");
  EXPECT_EQ(sent_[1].request_id, "r2");
}

}  // namespace
}  // namespace ondos::bridge
