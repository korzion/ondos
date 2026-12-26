// Saves GameManager's variable values to its file a moment after they change, as the bridge does: a slider sends up
// to 10 changes per second (IF-07), and one write after the last of them is enough.
#pragma once

#include <chrono>
#include <filesystem>
#include <optional>

#include "game_manager/game_variables.h"
#include "ondos/event_loop.h"

namespace ondos::control_station {

// The bridge's delay (tilting-platform/cpp/bridge/platform_bridge.h).
inline constexpr std::chrono::milliseconds kVariablesSaveDelay{1000};

// Runs in the loop thread.
class VariablesSaver {
 public:
  VariablesSaver(EventLoop& loop, std::filesystem::path file);
  ~VariablesSaver();
  // The timer holds a pointer to the object, so it must not move or be copied.
  VariablesSaver(const VariablesSaver&) = delete;
  VariablesSaver& operator=(const VariablesSaver&) = delete;
  VariablesSaver(VariablesSaver&&) = delete;
  VariablesSaver& operator=(VariablesSaver&&) = delete;

  // The first unsaved change starts the delay; changes that come before it ends go into the same write.
  void schedule(const GameVariables& values);

  // Writes what is not saved yet at once (at stop). Nothing to write, nothing written.
  void flush();

 private:
  void save();

  EventLoop& loop_;
  std::filesystem::path file_;
  std::optional<GameVariables> unsaved_;
  std::optional<EventLoop::TimerId> timer_;
};

}  // namespace ondos::control_station
