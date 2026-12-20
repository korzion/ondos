// Game states in which a cs/command is accepted (IF-07 command table, shared/interfaces/commands.json).
#pragma once

#include "ondos/generated/messages.h"

namespace ondos {

// Defined by gen.py. What a program does without a fresh game/state is its own rule (IF-05).
[[nodiscard]] bool is_command_allowed(msg::Command cmd, msg::State state);

}  // namespace ondos
