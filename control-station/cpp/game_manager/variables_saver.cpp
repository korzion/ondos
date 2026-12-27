#include "game_manager/variables_saver.h"

#include <utility>

#include "game_manager/variables_file.h"

namespace ondos::control_station {

VariablesSaver::VariablesSaver(EventLoop& loop, std::filesystem::path file) : loop_(loop), file_(std::move(file)) {}

VariablesSaver::~VariablesSaver() { flush(); }

void VariablesSaver::schedule(const GameVariables& values) {
  unsaved_ = values;
  if (timer_) {
    return;
  }
  timer_ = loop_.call_after(kVariablesSaveDelay, [this] {
    timer_.reset();
    save();
  });
}

void VariablesSaver::flush() {
  if (timer_) {
    loop_.cancel(*timer_);
    timer_.reset();
  }
  save();
}

void VariablesSaver::save() {
  if (!unsaved_) {
    return;
  }
  save_game_variables_file(file_, *unsaved_);
  unsaved_.reset();
}

}  // namespace ondos::control_station
