// The replies of IF-07 on sys/reply/<program>: sends them and keeps the commands that are still waiting for the
// platform. It knows neither the serial port nor the bus; the bridge gives it what it sees and a way to publish.
#pragma once

#include <functional>
#include <list>
#include <optional>
#include <string>
#include <vector>

#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "timers.h"

namespace ondos::bridge {

// Every function does nothing when request_id is empty: a message without a request_id gets no reply (IF-07).
class CommandReplies {
 public:
  using Publish = std::function<void(const msg::SysReply&)>;

  CommandReplies(EventLoop& loop, Publish publish);
  ~CommandReplies();
  CommandReplies(const CommandReplies&) = delete;
  CommandReplies& operator=(const CommandReplies&) = delete;

  // cmd is empty in a reply to cs/variables/<key>.
  void accepted(const std::string& request_id, std::optional<msg::Command> cmd,
                std::optional<std::string> reason = std::nullopt);
  void rejected(const std::string& request_id, std::optional<msg::Command> cmd, const std::string& reason);
  void done(const std::string& request_id, std::optional<msg::Command> cmd,
            std::optional<std::string> reason = std::nullopt);
  void failed(const std::string& request_id, std::optional<msg::Command> cmd, const std::string& reason);

  // Waits for a PlatformState with is_e_stop = wanted_is_e_stop, then replies done; replies failed if none comes
  // within kEStopConfirmTimeoutMs. Call it right after the command was sent (and accepted was replied).
  void wait_for_e_stop(const std::string& request_id, msg::Command cmd, bool wanted_is_e_stop);

  // Called with is_e_stop of every PlatformState.
  void report_e_stop_state(bool is_e_stop);

  // Waits for a GloveDataFwd with is_calibrated = true, then replies done, but only if the last one said false: if
  // the glove is calibrated or not known, accepted is the last reply (IF-07), since the bridge cannot see the end of
  // a new calibration. There is no agreed time for failed, so none is ever sent.
  void wait_for_glove_calibration(const std::string& request_id);

  // Called with is_calibrated of every GloveDataFwd.
  void report_glove_calibrated(bool is_calibrated);

  // Forgets the open waits without a reply: the bridge stops, so the app sees it go offline.
  void cancel_waits();

 private:
  struct EStopWait {
    std::string request_id;
    msg::Command cmd;
    bool wanted_is_e_stop;
    double command_at_s;
    bool is_old_report_seen = false;  // a report that was old enough came, with the other value
    OptionalTimer timeout_timer;
  };
  using EStopWaitIterator = std::list<EStopWait>::iterator;

  void reply(const std::string& request_id, std::optional<msg::Command> cmd, msg::ReplyResult result,
             std::optional<std::string> reason);
  void time_out(EStopWaitIterator wait);
  void finish_with_done(EStopWaitIterator wait);

  EventLoop& loop_;
  const Publish publish_;
  std::list<EStopWait> e_stop_waits_;  // a list: the iterators in the timers stay valid
  std::vector<std::string> calibration_request_ids_;
  std::optional<bool> is_glove_calibrated_;  // of the last GloveDataFwd
};

}  // namespace ondos::bridge
