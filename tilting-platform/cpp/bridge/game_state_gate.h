// IF-02 "The gate": what the bridge may send to the ESP32 depends on the last game/state, and only while it is fresh.
#pragma once

#include <optional>
#include <string>

#include "ondos/freshness.h"
#include "ondos/generated/messages.h"

namespace ondos::bridge {

class GameStateGate {
 public:
  GameStateGate();

  // The last message received counts, also when its timestamp_s is older than the one before it: it may be a retained
  // message of an earlier run, and then the gate must see it as old, not keep the newer state.
  void update(double timestamp_s, const msg::GameState& state);

  // The last game/state is at most kGameStateMaxAgeMs old at at_s (by its timestamp_s, IF-03).
  [[nodiscard]] bool is_fresh(double at_s) const;

  // A TargetTilt from the topic of topic_mode (ai or simple) may be sent: the game/state is fresh, playing, in that
  // mode, for the same maze, and both tilts are finite and fit a float32 (the packet holds a float).
  [[nodiscard]] bool allows_target(msg::Mode topic_mode, const std::string& target_maze_id, double target_tilt_x_deg,
                                   double target_tilt_y_deg, double at_s) const;

  // A Warning may be sent: the game/state is fresh and the mode is glove, in any state.
  [[nodiscard]] bool allows_warning(double at_s) const;

  // The game/state is fresh, playing, in glove mode (the glove injector of test A-T2 waits for it).
  [[nodiscard]] bool is_playing_in_glove_mode(double at_s) const;

 private:
  std::optional<msg::GameState> state_;
  Freshness freshness_;
};

}  // namespace ondos::bridge
