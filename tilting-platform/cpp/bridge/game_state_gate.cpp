#include "game_state_gate.h"

#include <cmath>
#include <limits>

#include "ondos/generated/topics.h"

namespace ondos::bridge {
namespace {

bool fits_float32(double tilt_deg) {
  return std::isfinite(tilt_deg) && std::fabs(tilt_deg) <= static_cast<double>(std::numeric_limits<float>::max());
}

}  // namespace

GameStateGate::GameStateGate() : freshness_(static_cast<double>(constants::kGameStateMaxAgeMs)) {}

void GameStateGate::update(double timestamp_s, const msg::GameState& state) {
  state_ = state;
  freshness_.forget();  // mark() keeps the newest timestamp, but the last game/state is the one that counts
  freshness_.mark(timestamp_s);
}

bool GameStateGate::is_fresh(double at_s) const { return freshness_.is_fresh(at_s); }

bool GameStateGate::allows_target(msg::Mode topic_mode, const std::string& target_maze_id, double target_tilt_x_deg,
                                  double target_tilt_y_deg, double at_s) const {
  if (!is_fresh(at_s)) {
    return false;
  }
  if (state_->state != msg::State::kPlaying || state_->mode != topic_mode) {
    return false;
  }
  if (!state_->maze_id || *state_->maze_id != target_maze_id) {
    return false;
  }
  return fits_float32(target_tilt_x_deg) && fits_float32(target_tilt_y_deg);
}

bool GameStateGate::allows_warning(double at_s) const {
  return is_fresh(at_s) && state_->mode == msg::Mode::kGlove;
}

bool GameStateGate::is_playing_in_glove_mode(double at_s) const {
  return is_fresh(at_s) && state_->state == msg::State::kPlaying && state_->mode == msg::Mode::kGlove;
}

}  // namespace ondos::bridge
