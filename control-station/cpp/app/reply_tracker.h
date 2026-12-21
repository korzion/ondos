// The replies to the app's commands and variable changes (IF-07 "In the Control Station", PORTING.md bus fix 2).
// One tracker serves GamePanel, the top bar's E-stop and VariablesPanel (#329).
//
// The app waits for the first reply of every program that answers. Without it within COMMAND_REPLY_TIMEOUT_MS the
// program is shown as "no reply" and the app stops waiting for it. After accepted it shows "in progress" until the
// last reply or until the program goes offline; for calibrate_glove, accepted may be the last reply, so it shows
// "calibration requested". A request counts as done only when every program answered done.
//
// Plain logic: the caller hands in the replies, the sys/online changes and the time (CommandSender does it).
#pragma once

#include <cstddef>
#include <deque>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "ondos/generated/messages.h"

namespace ondos::control_station {

enum class ReplyState {
  kWaiting,                // no reply yet, still inside the reply timeout
  kInProgress,             // accepted, waiting for done or failed
  kCalibrationRequested,   // calibrate_glove accepted; done or failed may follow or not
  kDone,
  kRejected,
  kFailed,
  kNoReply,                // no first reply within the reply timeout
  kWentOffline,            // accepted, then sys/online/<program> turned false
};

// The reply of one program to one request.
struct ProgramReply {
  std::string program;
  ReplyState state = ReplyState::kWaiting;
  std::string reason;  // why it was rejected or failed, or a note on done (a value limited to its range)
};

struct TrackedRequest {
  std::string request_id;
  std::optional<msg::Command> cmd;  // empty for a change of cs/variables/<key>
  double sent_s = 0.0;              // now_s() when it was published
  std::vector<ProgramReply> replies;  // one per program that answers
};

// The programs in the "Acted on by" column of the IF-07 command table, which answer the command on
// sys/reply/<program>.
std::vector<std::string_view> answering_programs(msg::Command cmd);

// True while the app still listens for a reply in this state.
bool is_listening(ReplyState state);

// A state in words, e.g. "no reply".
std::string_view state_text(ReplyState state);

// What the app shows for a request: "done" once every program answered done, otherwise each program with its
// state and reason, e.g. "game_manager: done; bridge: no reply".
std::string describe(const TrackedRequest& request);

class ReplyTracker {
 public:
  // Starts waiting for the first reply of each program. A request_id is used once.
  void track(std::string request_id, std::optional<msg::Command> cmd, const std::vector<std::string_view>& programs,
             double now_s);

  // A reply on sys/reply/<program>. Replies to unknown requests, from programs the request does not wait for, and
  // after the app stopped waiting are ignored.
  void on_reply(std::string_view program, const msg::SysReply& reply);

  // sys/online/<program>: a program that goes offline after accepted is no longer waited for.
  void on_online(std::string_view program, bool is_online);

  // Marks "no reply" where the first reply is later than the reply timeout.
  void check_timeouts(double now_s);

  // Drops a request nobody shows any more, so that it takes no place of the others. An unknown request_id is ignored.
  void forget(std::string_view request_id);

  // Empty for an unknown request_id, a forgotten one and one that is too old to be kept.
  [[nodiscard]] const TrackedRequest* find(std::string_view request_id) const;

 private:
  TrackedRequest* find_request(std::string_view request_id);

  std::deque<TrackedRequest> requests_;  // oldest first
};

}  // namespace ondos::control_station
