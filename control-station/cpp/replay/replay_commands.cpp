#include "replay/replay_commands.h"

#include <exception>
#include <iostream>
#include <utility>

#include "ondos/generated/topics.h"
#include "replay/replay_rules.h"

namespace ondos::control_station {
namespace {

BusOptions without_announcement(BusOptions options) {
  options.announce_online = false;
  return options;
}

// The error text of a damaged file can quote its bytes; a JSON message must be valid UTF-8.
std::string as_utf8(const std::string& text) {
  const std::string json = Json(text).dump(-1, ' ', false, Json::error_handler_t::replace);
  return Json::parse(json).get<std::string>();
}

}  // namespace

ReplayCommands::ReplayCommands(EventLoop& loop, BusOptions options)
    : loop_(loop),
      options_(std::move(options)),
      bus_(loop, std::string(kReplayProgram), without_announcement(options_)) {}

void ReplayCommands::listen(const std::filesystem::path& recordings) {
  recordings_ = recordings;
  connect();
}

void ReplayCommands::play(const std::filesystem::path& file, double speed, Replayer::Finished on_finished) {
  auto replayer = std::make_unique<Replayer>(loop_, options_, file, speed);
  connect();
  start(std::move(replayer), std::move(on_finished));
}

void ReplayCommands::close() {
  if (is_playing()) {
    replayer_->stop();
  }
  bus_.close();
}

bool ReplayCommands::is_playing() const { return replayer_ && !replayer_->is_finished(); }

std::optional<std::string> ReplayCommands::failure() const {
  return replayer_ ? replayer_->failure() : std::nullopt;
}

// The Bus has checked the message and dropped replayed and repeated ones.
void ReplayCommands::connect() {
  bus_.subscribe<msg::CsCommand>([this](const Delivered<msg::CsCommand>& command) { on_command(command.message); });
  bus_.connect();
}

void ReplayCommands::on_command(const msg::CsCommand& command) {
  switch (command.cmd) {
    case msg::Command::kReplay:
      if (recordings_) {  // in replay mode the tool plays its own file only
        reply(command, start_replay(*command.file, *command.speed));
      }
      return;
    case msg::Command::kReplayPause:
    case msg::Command::kReplayResume:
    case msg::Command::kReplayStop:
      reply(command, control_replay(command.cmd));
      return;
    case msg::Command::kReplaySeek:
      seek(command);
      return;
    default:
      return;  // another program acts on it
  }
}

ReplayCommands::Rejection ReplayCommands::start_replay(const std::string& file_name, double speed) {
  if (is_playing()) {
    return "a replay is already playing";
  }
  const auto path = recording_path(*recordings_, file_name);
  if (!path) {
    return "not a recording file name: " + file_name;
  }
  try {
    auto replayer = std::make_unique<Replayer>(loop_, options_, *path, speed);
    if (!replayer->has_lines()) {
      return "the recording has no line that can be played";
    }
    start(std::move(replayer), {});
  } catch (const std::exception& error) {
    return as_utf8(error.what());
  }
  return std::nullopt;
}

ReplayCommands::Rejection ReplayCommands::control_replay(msg::Command cmd) {
  if (!is_playing()) {
    return "no replay is playing";
  }
  if (cmd == msg::Command::kReplayPause) {
    replayer_->pause();
  } else if (cmd == msg::Command::kReplayResume) {
    replayer_->resume();
  } else {
    replayer_->stop();
  }
  return std::nullopt;
}

// A long recording takes seconds to read, so the answer is accepted first, then done or failed.
void ReplayCommands::seek(const msg::CsCommand& command) {
  if (!is_playing()) {
    reply(command, "no replay is playing");
    return;
  }
  if (replayer_->is_seeking()) {
    reply(command, "the replay is still going to another position");
    return;
  }
  try {
    replayer_->seek(*command.position_s, [this, command](bool is_done) {
      if (is_done) {
        send_reply(command, msg::ReplyResult::kDone, std::nullopt);
      } else {
        send_reply(command, msg::ReplyResult::kFailed, "the replay was stopped");
      }
    });
  } catch (const std::exception& error) {
    reply(command, as_utf8(error.what()));
    return;
  }
  send_reply(command, msg::ReplyResult::kAccepted, std::nullopt);
}

void ReplayCommands::start(std::unique_ptr<Replayer> replayer, Replayer::Finished on_finished) {
  replayer_ = std::move(replayer);
  replayer_->start([this, on_finished = std::move(on_finished)] {
    if (const auto& failure = replayer_->failure()) {
      std::cerr << "replay ended: " << *failure << std::endl;
    } else {
      std::cout << replayer_->summary() << std::endl;
    }
    if (on_finished) {
      on_finished();
    }
  });
}

// Done when it took effect (replay: the file is open and starts to play), or rejected.
void ReplayCommands::reply(const msg::CsCommand& command, const Rejection& rejection) {
  if (rejection) {
    std::cout << "refused cs/command " << msg::to_string(command.cmd) << ": " << *rejection << std::endl;
  }
  send_reply(command, rejection ? msg::ReplyResult::kRejected : msg::ReplyResult::kDone, rejection);
}

void ReplayCommands::send_reply(const msg::CsCommand& command, msg::ReplyResult result,
                                const std::optional<std::string>& reason) {
  if (!command.request_id) {
    return;
  }
  msg::SysReply answer;
  answer.request_id = *command.request_id;
  answer.cmd = command.cmd;
  answer.result = result;
  answer.reason = reason;
  bus_.publish(topics::sys_reply(kReplayProgram), message_fields(answer));
}

}  // namespace ondos::control_station
