#include "fixtures/pretend_module.h"

#include <algorithm>
#include <array>
#include <string_view>
#include <utility>

#include "ondos/generated/topics.h"

namespace ondos::control_station {
namespace {

constexpr char kRequestIdField[] = "request_id";
// The fields of cs/variables/<key> that are no variables (IF-03, IF-07).
constexpr std::array<std::string_view, 5> kOtherFields{"timestamp_s", "seq", "version", "writer", kRequestIdField};

BusOptions without_checks(BusOptions options) {
  options.check_messages = false;
  return options;
}

bool is_variable(const std::string& field) {
  return std::find(kOtherFields.begin(), kOtherFields.end(), field) == kOtherFields.end();
}

auto has_name(const std::string& name) {
  return [&name](const msg::VariableSpecEntry& variable) { return variable.name == name; };
}

CheckedValue accepted(const Json& value) { return {value, msg::ReplyResult::kDone, std::nullopt}; }

CheckedValue rejected(const msg::VariableSpecEntry& variable, const std::string& reason) {
  return {variable.value, msg::ReplyResult::kRejected, variable.name + ": " + reason};
}

}  // namespace

CheckedValue check_value(const msg::VariableSpecEntry& variable, const Json& value) {
  if (variable.choices) {
    const std::vector<Json>& choices = *variable.choices;
    const bool is_choice = std::find(choices.begin(), choices.end(), value) != choices.end();
    return is_choice ? accepted(value) : rejected(variable, value.dump() + " is not one of the choices");
  }
  if (variable.value.is_number() ? !value.is_number() : value.type() != variable.value.type()) {
    return rejected(variable, value.dump() + " has the wrong type");
  }
  if (variable.min && value < Json(*variable.min)) {
    return {Json(*variable.min), msg::ReplyResult::kDone, variable.name + " limited to its minimum"};
  }
  if (variable.max && value > Json(*variable.max)) {
    return {Json(*variable.max), msg::ReplyResult::kDone, variable.name + " limited to its maximum"};
  }
  return accepted(value);
}

PretendModule::PretendModule(EventLoop& loop, BusOptions options, std::string key)
    : loop_(loop),
      key_(std::move(key)),
      bus_(loop, std::string(config_key_owner(key_)), without_checks(std::move(options))) {
  bus_.subscribe(topics::cs_variables(key_), [this](const ReceivedMessage& received) { on_change(received); });
}

void PretendModule::start() { bus_.connect(); }

bool PretendModule::is_connected() const { return bus_.is_connected(); }

void PretendModule::publish_spec(std::vector<msg::VariableSpecEntry> variables) {
  spec_.variables = std::move(variables);
  answers_.clear();
  publish();
}

void PretendModule::set_answer(const std::string& name, ModuleAnswer answer) { answers_[name] = std::move(answer); }

Json PretendModule::value(const std::string& name) const {
  const auto found = std::find_if(spec_.variables.begin(), spec_.variables.end(), has_name(name));
  return found == spec_.variables.end() ? Json(nullptr) : found->value;
}

const std::vector<PretendModule::ReceivedChange>& PretendModule::changes() const { return changes_; }

void PretendModule::on_change(const ReceivedMessage& received) {
  changes_.push_back({received.t_recv_s, received.message});
  const Json request_id = received.message.value(kRequestIdField, Json(nullptr));
  for (const auto& [name, value] : received.message.items()) {
    if (!is_variable(name)) {
      continue;
    }
    const auto found = answers_.find(name);
    const ModuleAnswer answer = found == answers_.end() ? ModuleAnswer{} : found->second;
    if (answer.kind == ModuleAnswer::Kind::kNone) {
      continue;
    }
    if (answer.delay.count() == 0) {
      answer_change(name, answer, value, request_id);
    } else {
      loop_.call_after(answer.delay, [this, name = name, answer, value = value, request_id] {
        answer_change(name, answer, value, request_id);
      });
    }
  }
}

// The spec goes out before the reply: with the last reply the app shows the value in the spec again.
// ASSUMPTION: IF-07 does not give the order of the two (rule 9, recorded in #92).
void PretendModule::answer_change(const std::string& name, const ModuleAnswer& answer, const Json& value,
                                  const Json& request_id) {
  msg::VariableSpecEntry* variable = find_variable(name);
  CheckedValue checked{Json(nullptr), msg::ReplyResult::kRejected, name + ": not in the spec"};
  if (variable != nullptr) {
    checked = answer.kind == ModuleAnswer::Kind::kFixed
                  ? CheckedValue{answer.fixed_value, msg::ReplyResult::kDone, name + " set by the module"}
                  : check_value(*variable, value);
    variable->value = checked.value;
    publish();
  }
  if (request_id.is_string()) {
    msg::SysReply reply;
    reply.request_id = request_id.get<std::string>();
    reply.result = checked.result;
    reply.reason = checked.reason;
    bus_.publish(topics::sys_reply(config_key_owner(key_)), message_fields(reply));
  }
}

void PretendModule::publish() { bus_.publish(topics::variables_spec(key_), message_fields(spec_)); }

msg::VariableSpecEntry* PretendModule::find_variable(const std::string& name) {
  const auto found = std::find_if(spec_.variables.begin(), spec_.variables.end(), has_name(name));
  return found == spec_.variables.end() ? nullptr : &*found;
}

}  // namespace ondos::control_station
