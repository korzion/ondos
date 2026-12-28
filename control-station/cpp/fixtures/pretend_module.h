// Stands in for the owner of a config key in the variables test (E-T5).
//
// PretendModule publishes <key>/variables_spec and answers cs/variables/<key> as the test sets for each variable: as
// IF-07 asks (check, limit, publish the spec again), with a value of its own, late, or not at all.
// ASSUMPTION: E-T5 plays the module itself instead of the fixture publisher (rule 9, recorded in #92).
#pragma once

#include <chrono>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ondos/bus.h"
#include "ondos/event_loop.h"
#include "ondos/generated/messages.h"
#include "ondos/json.h"

namespace ondos::control_station {

// How the module answers a change of one variable.
struct ModuleAnswer {
  enum class Kind {
    kApply,  // as IF-07 asks of a module
    kFixed,  // with fixed_value, whatever was sent
    kNone,   // no reply and no new spec
  };
  Kind kind = Kind::kApply;
  Json fixed_value;
  std::chrono::milliseconds delay{0};
};

// What a module does with a value it receives (IF-07): a number is limited to min..max; a wrong type, or a choice that
// is not in the list, is rejected and the old value kept.
struct CheckedValue {
  Json value;  // the value in use afterwards
  msg::ReplyResult result = msg::ReplyResult::kDone;
  std::optional<std::string> reason;
};
CheckedValue check_value(const msg::VariableSpecEntry& variable, const Json& value);

// Everything runs in the loop thread: call it from there (or before run()).
class PretendModule {
 public:
  struct ReceivedChange {
    double t_recv_s = 0.0;
    Json message;  // cs/variables/<key> with the envelope
  };

  // key is one of the config keys of IF-07. The bus's checks are off, so that a wrong message of the app reaches the
  // test instead of being dropped; the caller checks its specs.
  PretendModule(EventLoop& loop, BusOptions options, std::string key);
  ~PretendModule() = default;
  // The subscription holds a pointer to the object, so it must not move or be copied.
  PretendModule(const PretendModule&) = delete;
  PretendModule& operator=(const PretendModule&) = delete;
  PretendModule(PretendModule&&) = delete;
  PretendModule& operator=(PretendModule&&) = delete;

  void start();
  [[nodiscard]] bool is_connected() const;

  // Publishes a new spec, as a module does after a change of its own. Every variable is answered with kApply again.
  void publish_spec(std::vector<msg::VariableSpecEntry> variables);

  void set_answer(const std::string& name, ModuleAnswer answer);

  // The value the module reports now; null for a variable that is not in its spec.
  [[nodiscard]] Json value(const std::string& name) const;

  // Every cs/variables/<key> so far, in the order of arrival.
  [[nodiscard]] const std::vector<ReceivedChange>& changes() const;

 private:
  void on_change(const ReceivedMessage& received);
  void answer_change(const std::string& name, const ModuleAnswer& answer, const Json& value, const Json& request_id);
  void publish();
  [[nodiscard]] msg::VariableSpecEntry* find_variable(const std::string& name);

  EventLoop& loop_;
  std::string key_;
  Bus bus_;
  msg::VariablesSpec spec_;
  std::map<std::string, ModuleAnswer> answers_;  // by variable name; a missing one means kApply
  std::vector<ReceivedChange> changes_;
};

}  // namespace ondos::control_station
