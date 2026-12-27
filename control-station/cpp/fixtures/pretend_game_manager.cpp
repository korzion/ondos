#include "fixtures/pretend_game_manager.h"

#include <string>
#include <utility>

#include "fixtures/timer_period.h"
#include "ondos/generated/topics.h"

namespace ondos::control_station {

PretendGameManager::PretendGameManager(EventLoop& loop, BusOptions options, Json state_fields, double rate_hz)
    : loop_(loop),
      period_ms_(period_from_rate(rate_hz, "PretendGameManager")),
      bus_(loop, std::string(msg::to_string(msg::Writer::kGameManager)), std::move(options)),
      state_fields_(std::move(state_fields)) {}

PretendGameManager::~PretendGameManager() {
  if (timer_) {
    loop_.cancel(*timer_);
    bus_.close();
  }
}

void PretendGameManager::start() {
  if (timer_) {
    return;
  }
  bus_.connect();
  timer_ = loop_.call_every(period_ms_, [this] { bus_.publish(topics::kGameState, state_fields_); });
}

void PretendGameManager::set_state(msg::State state) { state_fields_["state"] = msg::to_string(state); }

}  // namespace ondos::control_station
