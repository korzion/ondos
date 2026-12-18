#include "command_replies.h"

#include <chrono>
#include <iterator>
#include <utility>

#include "e_stop_timing.h"
#include "ondos/clock.h"
#include "ondos/generated/topics.h"

namespace ondos::bridge {
namespace {

const std::string kStillReportsReason = "the platform still reports the E-stop";
const std::string kDoesNotReportReason = "the platform does not report the E-stop";
const std::string kNoReportReason = "no report from the platform";

}  // namespace

CommandReplies::CommandReplies(EventLoop& loop, Publish publish) : loop_(loop), publish_(std::move(publish)) {}

CommandReplies::~CommandReplies() { cancel_waits(); }

void CommandReplies::accepted(const std::string& request_id, std::optional<msg::Command> cmd,
                              std::optional<std::string> reason) {
  reply(request_id, cmd, msg::ReplyResult::kAccepted, std::move(reason));
}

void CommandReplies::rejected(const std::string& request_id, std::optional<msg::Command> cmd,
                              const std::string& reason) {
  reply(request_id, cmd, msg::ReplyResult::kRejected, reason);
}

void CommandReplies::done(const std::string& request_id, std::optional<msg::Command> cmd,
                          std::optional<std::string> reason) {
  reply(request_id, cmd, msg::ReplyResult::kDone, std::move(reason));
}

void CommandReplies::failed(const std::string& request_id, std::optional<msg::Command> cmd,
                            const std::string& reason) {
  reply(request_id, cmd, msg::ReplyResult::kFailed, reason);
}

void CommandReplies::reply(const std::string& request_id, std::optional<msg::Command> cmd, msg::ReplyResult result,
                           std::optional<std::string> reason) {
  if (request_id.empty()) {
    return;
  }
  msg::SysReply message;
  message.request_id = request_id;
  message.cmd = cmd;
  message.result = result;
  message.reason = std::move(reason);
  publish_(message);
}

// ---- e_stop and clear_e_stop

void CommandReplies::wait_for_e_stop(const std::string& request_id, msg::Command cmd, bool wanted_is_e_stop) {
  if (request_id.empty()) {
    return;
  }
  e_stop_waits_.push_back(EStopWait{request_id, cmd, wanted_is_e_stop, now_s(), false, std::nullopt});
  const EStopWaitIterator wait = std::prev(e_stop_waits_.end());
  wait->timeout_timer = loop_.call_after(std::chrono::milliseconds(constants::kEStopConfirmTimeoutMs),
                                         [this, wait] { time_out(wait); });
}

void CommandReplies::report_e_stop_state(bool is_e_stop) {
  for (auto wait = e_stop_waits_.begin(); wait != e_stop_waits_.end();) {
    const auto next = std::next(wait);
    // A younger report may have been sent before the command reached the board.
    const double command_ms_ago = (now_s() - wait->command_at_s) * 1000.0;
    if (command_ms_ago >= static_cast<double>(kMinEStopReportDelay.count())) {
      if (is_e_stop == wait->wanted_is_e_stop) {
        finish_with_done(wait);
      } else {
        wait->is_old_report_seen = true;
      }
    }
    wait = next;
  }
}

void CommandReplies::finish_with_done(EStopWaitIterator wait) {
  cancel_timer(loop_, wait->timeout_timer);
  done(wait->request_id, wait->cmd);
  e_stop_waits_.erase(wait);
}

void CommandReplies::time_out(EStopWaitIterator wait) {
  wait->timeout_timer.reset();  // it has run
  std::string reason = kNoReportReason;
  if (wait->is_old_report_seen) {
    reason = wait->wanted_is_e_stop ? kDoesNotReportReason : kStillReportsReason;
  }
  failed(wait->request_id, wait->cmd, reason);
  e_stop_waits_.erase(wait);
}

// ---- calibrate_glove

void CommandReplies::wait_for_glove_calibration(const std::string& request_id) {
  const bool is_known_uncalibrated = is_glove_calibrated_.has_value() && !*is_glove_calibrated_;
  if (request_id.empty() || !is_known_uncalibrated) {
    return;
  }
  calibration_request_ids_.push_back(request_id);
}

void CommandReplies::report_glove_calibrated(bool is_calibrated) {
  is_glove_calibrated_ = is_calibrated;
  if (!is_calibrated) {
    return;
  }
  const std::vector<std::string> request_ids = std::exchange(calibration_request_ids_, {});
  for (const std::string& request_id : request_ids) {
    done(request_id, msg::Command::kCalibrateGlove);
  }
}

void CommandReplies::cancel_waits() {
  for (EStopWait& wait : e_stop_waits_) {
    cancel_timer(loop_, wait.timeout_timer);
  }
  e_stop_waits_.clear();
  calibration_request_ids_.clear();
}

}  // namespace ondos::bridge
