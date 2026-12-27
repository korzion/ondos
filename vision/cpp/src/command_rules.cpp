#include "ondos/vision/command_rules.h"

#include "ondos/command_rules.h"
#include "ondos/generated/topics.h"

namespace ondos::vision {
namespace {

constexpr double kMsPerS = 1000.0;

bool is_stale(const Delivered<msg::GameState>& game_state, double now_s) {
  const double age_ms = (now_s - game_state.envelope.timestamp_s) * kMsPerS;
  return age_ms > constants::kGameStateMaxAgeMs;
}

}  // namespace

bool is_vision_command(msg::Command cmd) {
  return cmd == msg::Command::kReadMaze || cmd == msg::Command::kCalibrateCamera || cmd == msg::Command::kSetTarget;
}

bool is_command_allowed(msg::Command cmd, const std::optional<Delivered<msg::GameState>>& latest_game_state,
                        double now_s) {
  if (!is_vision_command(cmd)) {
    return false;
  }
  if (!latest_game_state || is_stale(*latest_game_state, now_s)) {
    return true;
  }
  return ondos::is_command_allowed(cmd, latest_game_state->message.state);
}

}  // namespace ondos::vision
