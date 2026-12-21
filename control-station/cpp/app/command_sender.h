// Publishes the app's commands and variable changes with a request_id and follows their replies (IF-07, PORTING.md
// bus fixes 2 and 3). GamePanel and the top bar's E-stop send commands through it, VariablesPanel the variable changes.
#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

#include "app/reply_tracker.h"
#include "ondos/bus.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

class CommandSender {
 public:
  // Subscribes to sys/reply/+ (replayed replies accepted: the replay tool answers as writer replay) and sys/online/+.
  explicit CommandSender(Bus& bus);
  ~CommandSender();
  CommandSender(const CommandSender&) = delete;
  CommandSender& operator=(const CommandSender&) = delete;
  CommandSender(CommandSender&&) = delete;
  CommandSender& operator=(CommandSender&&) = delete;

  // Publishes cs/command with a new request_id (the one in command is replaced) and starts waiting for the programs
  // that act on it. Returns the request_id. Sends nothing and returns no value while the bus is not connected:
  // cs/command is a live topic, which the bus would drop (bus.h).
  std::optional<std::string> send_command(msg::CsCommand command);

  // Publishes one change on cs/variables/<key> with a new request_id and starts waiting for the owner of the key
  // (config_key_owner). Returns the request_id; sends nothing and returns no value while the bus is not connected, as
  // send_command. Bus fix 3: one change per message.
  std::optional<std::string> send_variable_change(std::string_view key, std::string_view name, Json value);

  // Stops following a request whose sender no longer shows it: a newer change of the same variable replaced it.
  void forget(std::string_view request_id);

  // Marks "no reply" where a first reply is late; the app calls it on a timer.
  void check_timeouts();

  [[nodiscard]] const ReplyTracker& tracker() const;

  // A command and the answer to it, as a panel shows them. request_id is what send_command() returned.
  [[nodiscard]] std::string command_status(msg::Command cmd, const std::optional<std::string>& request_id) const;

 private:
  std::string next_request_id();

  Bus& bus_;
  ReplyTracker tracker_;
  std::string request_id_prefix_;  // unique per app start, so a late reply to a previous run answers nothing
  std::uint64_t request_count_ = 0;
  SubscriptionId reply_subscription_;
  SubscriptionId online_subscription_;
};

}  // namespace ondos::control_station
