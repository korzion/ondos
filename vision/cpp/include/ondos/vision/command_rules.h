// When Vision accepts a cs/command (IF-04 vision/maze rules, IF-07 command table; vision/command_rules.py).
#pragma once

#include <optional>

#include "ondos/generated/messages.h"
#include "ondos/message.h"

namespace ondos::vision {

// True for the cs/command commands that Vision acts on: read_maze, calibrate_camera and set_target.
[[nodiscard]] bool is_vision_command(msg::Command cmd);

// Whether Vision runs cmd now. A fresh game/state (at most GAME_STATE_MAX_AGE_MS old by its envelope timestamp_s)
// decides through the IF-07 command table (ondos::is_command_allowed). Without one, Vision accepts its commands
// (IF-05 game/state readers: "Vision: keep tracking; accept read_maze / calibrate_camera").
// ASSUMPTION (#308): IF-05 does not name set_target there; it is treated as the other two.
// latest_game_state is the newest game/state, empty before the first. False for a command that is not a Vision
// command.
[[nodiscard]] bool is_command_allowed(msg::Command cmd,
                                      const std::optional<Delivered<msg::GameState>>& latest_game_state, double now_s);

}  // namespace ondos::vision
