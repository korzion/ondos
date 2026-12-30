#include "app/reply_tracker.h"

#include <algorithm>
#include <utility>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

// Program ids of IF-03.
constexpr std::string_view kGameManagerId = "game_manager";
constexpr std::string_view kBridgeId = "bridge";
constexpr std::string_view kVisionId = "vision";
constexpr std::string_view kReplayId = "replay";

constexpr double kMsPerS = 1000.0;
constexpr double kReplyTimeoutS = constants::kCommandReplyTimeoutMs / kMsPerS;

// The app keeps the latest requests only; a panel shows the state of its last one.
constexpr std::size_t kMaxTrackedRequests = 64;

// The state a program is in after its reply; accepted keeps an earlier accepted as it is.
ReplyState state_after(const TrackedRequest& request, msg::ReplyResult result) {
  switch (result) {
    case msg::ReplyResult::kAccepted:
      return request.cmd == msg::Command::kCalibrateGlove ? ReplyState::kCalibrationRequested
                                                          : ReplyState::kInProgress;
    case msg::ReplyResult::kDone:
      return ReplyState::kDone;
    case msg::ReplyResult::kRejected:
      return ReplyState::kRejected;
    case msg::ReplyResult::kFailed:
      return ReplyState::kFailed;
  }
  return ReplyState::kWaiting;
}

bool is_plain_done(const ProgramReply& reply) { return reply.state == ReplyState::kDone && reply.reason.empty(); }

}  // namespace

std::vector<std::string_view> answering_programs(msg::Command cmd) {
  switch (cmd) {
    case msg::Command::kStart:
    case msg::Command::kPause:
    case msg::Command::kResume:
    case msg::Command::kStop:
    case msg::Command::kNewGame:
    case msg::Command::kSetMode:
      return {kGameManagerId};
    case msg::Command::kEStop:
    case msg::Command::kClearEStop:
      return {kGameManagerId, kBridgeId};
    case msg::Command::kReadMaze:
    case msg::Command::kCalibrateCamera:
    case msg::Command::kSetTarget:
      return {kVisionId};
    case msg::Command::kCalibrateGlove:
      return {kBridgeId};
    case msg::Command::kReplay:
    case msg::Command::kReplayPause:
    case msg::Command::kReplayResume:
    case msg::Command::kReplayStop:
    case msg::Command::kReplaySeek:
      return {kReplayId};
  }
  return {};
}

bool is_listening(ReplyState state) {
  return state == ReplyState::kWaiting || state == ReplyState::kInProgress ||
         state == ReplyState::kCalibrationRequested;
}

std::string_view state_text(ReplyState state) {
  switch (state) {
    case ReplyState::kWaiting:
      return "waiting";
    case ReplyState::kInProgress:
      return "in progress";
    case ReplyState::kCalibrationRequested:
      return "calibration requested";
    case ReplyState::kDone:
      return "done";
    case ReplyState::kRejected:
      return "rejected";
    case ReplyState::kFailed:
      return "failed";
    case ReplyState::kNoReply:
      return "no reply";
    case ReplyState::kWentOffline:
      return "went offline";
  }
  return "";
}

std::string describe(const TrackedRequest& request) {
  if (std::all_of(request.replies.begin(), request.replies.end(), is_plain_done)) {
    return std::string(state_text(ReplyState::kDone));
  }
  std::string text;
  for (const ProgramReply& reply : request.replies) {
    if (!text.empty()) {
      text += "; ";
    }
    text += reply.program + ": " + std::string(state_text(reply.state));
    if (!reply.reason.empty()) {
      text += " (" + reply.reason + ")";
    }
  }
  return text;
}

void ReplyTracker::track(std::string request_id, std::optional<msg::Command> cmd,
                         const std::vector<std::string_view>& programs, double now_s) {
  TrackedRequest request{std::move(request_id), cmd, now_s, {}};
  for (const std::string_view program : programs) {
    request.replies.push_back(ProgramReply{std::string(program), ReplyState::kWaiting, {}});
  }
  requests_.push_back(std::move(request));
  if (requests_.size() > kMaxTrackedRequests) {
    requests_.pop_front();
  }
}

void ReplyTracker::on_reply(std::string_view program, const msg::SysReply& reply) {
  TrackedRequest* request = find_request(reply.request_id);
  if (request == nullptr) {
    return;
  }
  for (ProgramReply& program_reply : request->replies) {
    if (program_reply.program != program || !is_listening(program_reply.state)) {
      continue;
    }
    program_reply.state = state_after(*request, reply.result);
    program_reply.reason = reply.reason.value_or("");
  }
}

void ReplyTracker::on_online(std::string_view program, bool is_online) {
  if (is_online) {
    return;
  }
  for (TrackedRequest& request : requests_) {
    for (ProgramReply& program_reply : request.replies) {
      if (program_reply.program == program && program_reply.state == ReplyState::kInProgress) {
        program_reply.state = ReplyState::kWentOffline;
      }
    }
  }
}

void ReplyTracker::check_timeouts(double now_s) {
  for (TrackedRequest& request : requests_) {
    if (now_s - request.sent_s < kReplyTimeoutS) {
      continue;
    }
    for (ProgramReply& program_reply : request.replies) {
      if (program_reply.state == ReplyState::kWaiting) {
        program_reply.state = ReplyState::kNoReply;
      }
    }
  }
}

void ReplyTracker::forget(std::string_view request_id) {
  const auto is_forgotten = [request_id](const TrackedRequest& request) { return request.request_id == request_id; };
  requests_.erase(std::remove_if(requests_.begin(), requests_.end(), is_forgotten), requests_.end());
}

const TrackedRequest* ReplyTracker::find(std::string_view request_id) const {
  const auto found = std::find_if(requests_.begin(), requests_.end(),
                                  [request_id](const TrackedRequest& request) { return request.request_id == request_id; });
  return found == requests_.end() ? nullptr : &*found;
}

TrackedRequest* ReplyTracker::find_request(std::string_view request_id) {
  return const_cast<TrackedRequest*>(std::as_const(*this).find(request_id));
}

}  // namespace ondos::control_station
