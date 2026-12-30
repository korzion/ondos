// The replay commands of cs/command (IF-07) and their replies on sys/reply/replay: replay, replay_pause,
// replay_resume, replay_stop and replay_seek. One replay plays at a time.
//
// The commands arrive on a Bus of their own that does not announce sys/online/replay: the Control Station reads that
// topic as "a file is playing now", so only the Bus of the Replayer announces it.
#pragma once

#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <string>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "replay/replayer.h"

namespace ondos::control_station {

class ReplayCommands {
 public:
  ReplayCommands(EventLoop& loop, BusOptions options);

  // listen mode: waits for cs/command replay; its file is a name in this folder.
  void listen(const std::filesystem::path& recordings);

  // replay mode: plays this file; pause, resume and stop come from cs/command. Throws as the Replayer constructor.
  void play(const std::filesystem::path& file, double speed, Replayer::Finished on_finished);

  // Ends a replay that still plays and closes the connection.
  void close();

  [[nodiscard]] bool is_playing() const;

  // Why the last replay could not be played (no broker answered); no value otherwise.
  [[nodiscard]] std::optional<std::string> failure() const;

 private:
  // Why a command was refused; no value when it took effect.
  using Rejection = std::optional<std::string>;

  void connect();
  void on_command(const msg::CsCommand& command);
  Rejection start_replay(const std::string& file_name, double speed);
  Rejection control_replay(msg::Command cmd);
  void seek(const msg::CsCommand& command);
  void start(std::unique_ptr<Replayer> replayer, Replayer::Finished on_finished);
  // One reply: done, or rejected.
  void reply(const msg::CsCommand& command, const Rejection& rejection);
  void send_reply(const msg::CsCommand& command, msg::ReplyResult result, const std::optional<std::string>& reason);

  EventLoop& loop_;
  BusOptions options_;
  Bus bus_;
  std::optional<std::filesystem::path> recordings_;  // listen mode only
  std::unique_ptr<Replayer> replayer_;               // the last replay, also after it has finished
};

}  // namespace ondos::control_station
