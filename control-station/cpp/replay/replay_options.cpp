#include "replay/replay_options.h"

#include <cstddef>
#include <stdexcept>
#include <utility>

#include "program_support/program_support.h"
#include "replay/replay_rules.h"

namespace ondos::control_station {
namespace {

double parse_speed(const std::string& text) {
  std::size_t used = 0;
  double speed = 0.0;
  try {
    speed = std::stod(text, &used);
  } catch (const std::logic_error&) {  // not a number, or out of range
    used = 0;
  }
  if (used == 0 || used != text.size() || !is_replay_speed(speed)) {
    throw std::invalid_argument("speed must be 0.5, 1 or 2: " + text);
  }
  return speed;
}

ReplayMode parse_mode(const std::string& text) {
  if (text == "replay") {
    return ReplayMode::kReplay;
  }
  if (text == "fixture") {
    return ReplayMode::kFixture;
  }
  if (text == "listen") {
    return ReplayMode::kListen;
  }
  throw std::invalid_argument("unknown mode: " + text);
}

void set_option(ReplayOptions& options, const std::string& name, const std::string& value) {
  if (name == "--host") {
    options.bus.host = value;
  } else if (name == "--port") {
    options.bus.port = parse_port(value);
  } else if (name == "--speed" && options.mode == ReplayMode::kReplay) {
    options.speed = parse_speed(value);
  } else if (name == "--recordings" && options.mode == ReplayMode::kListen) {
    options.recordings = value;
  } else {
    throw std::invalid_argument("unknown option for this mode: " + name);
  }
}

bool is_option(const std::string& argument) { return argument.rfind("--", 0) == 0; }

}  // namespace

const char* const kReplayUsage =
    "usage: replay [--host H] [--port P] [listen] [--recordings FOLDER]   wait for cs/command replay\n"
    "       replay [--host H] [--port P] replay FILE [--speed 0.5|1|2]    play a recording\n"
    "       replay [--host H] [--port P] fixture FILE                     play a fixture on a test broker";

ReplayOptions parse_replay_options(const std::vector<std::string>& arguments) {
  ReplayOptions options;
  std::vector<std::pair<std::string, std::string>> named_values;  // checked when the mode is known
  bool has_mode = false;
  for (std::size_t i = 0; i < arguments.size(); ++i) {
    const std::string& argument = arguments[i];
    if (is_option(argument)) {
      if (i + 1 == arguments.size()) {
        throw std::invalid_argument("no value for " + argument);
      }
      ++i;
      named_values.emplace_back(argument, arguments[i]);
    } else if (!has_mode) {
      options.mode = parse_mode(argument);
      has_mode = true;
    } else if (options.mode != ReplayMode::kListen && options.file.empty()) {
      options.file = argument;
    } else {
      throw std::invalid_argument("unexpected argument: " + argument);
    }
  }
  if (options.mode != ReplayMode::kListen && options.file.empty()) {
    throw std::invalid_argument("no file given");
  }
  for (const auto& [name, value] : named_values) {
    set_option(options, name, value);
  }
  return options;
}

}  // namespace ondos::control_station
