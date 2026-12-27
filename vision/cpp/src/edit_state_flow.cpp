#include "ondos/vision/edit_state_flow.h"

#include <utility>

namespace ondos::vision {

EditStateFlow::EditStateFlow(EditDetector::Clock clock) : clock_(std::move(clock)) {}

msg::EditState EditStateFlow::state() const {
  switch (phase_) {
    case Phase::kClear:
      return msg::EditState::kClear;
    case Phase::kScanning:
      return msg::EditState::kRescanning;
    case Phase::kFailed:
      return msg::EditState::kOccluded;
    case Phase::kWaiting:
      break;
  }
  return held_state_;
}

std::optional<msg::EditReason> EditStateFlow::reason() const {
  switch (phase_) {
    case Phase::kClear:
      return has_path_ ? std::nullopt : std::optional<msg::EditReason>(msg::EditReason::kNoPath);
    case Phase::kScanning:
      return std::nullopt;
    case Phase::kFailed:
      return failure_reason_;
    case Phase::kWaiting:
      break;
  }
  return held_reason_;
}

const std::optional<std::string>& EditStateFlow::maze_id() const { return maze_id_; }

msg::VisionEditState EditStateFlow::fields() const {
  msg::VisionEditState fields;
  fields.state = state();
  fields.maze_id = maze_id_;
  fields.reason = reason();
  return fields;
}

EditStateStep EditStateFlow::update(const EditObservation& observation) {
  EditStateStep result;
  if (observation.state == msg::EditState::kHandPresent || observation.state == msg::EditState::kOccluded) {
    if (!(phase_ == Phase::kScanning && is_manual_scan_)) {
      result.cancel_scan = phase_ == Phase::kScanning;
      result.stop_routes = phase_ != Phase::kWaiting;  // once per edit; while waiting they are stopped already
      phase_ = Phase::kWaiting;
      held_state_ = observation.state;
      held_reason_ = observation.reason;
    }
  } else if (observation.is_rescan_due && (phase_ == Phase::kWaiting || phase_ == Phase::kClear)) {
    phase_ = Phase::kScanning;
    is_manual_scan_ = false;
    result.start_scan = true;
  }
  result.is_publish_due = is_publish_due();
  return result;
}

EditStateStep EditStateFlow::begin_manual_scan() {
  phase_ = Phase::kScanning;
  is_manual_scan_ = true;
  EditStateStep result = step();
  result.start_scan = true;
  return result;
}

EditStateStep EditStateFlow::scan_succeeded(const std::string& maze_id, bool has_path) {
  if (phase_ == Phase::kScanning) {
    is_manual_scan_ = false;
    phase_ = Phase::kClear;
    maze_id_ = maze_id;
    has_path_ = has_path;
  }
  return step();
}

EditStateStep EditStateFlow::target_changed(bool has_path) {
  if (phase_ == Phase::kClear) {
    has_path_ = has_path;
  }
  return step();
}

EditStateStep EditStateFlow::scan_failed(std::optional<msg::EditReason> reason) {
  if (phase_ == Phase::kScanning) {
    is_manual_scan_ = false;
    phase_ = Phase::kFailed;
    failure_reason_ = reason.value_or(msg::EditReason::kScanInvalid);  // a failed scan always shows a reason
  }
  return step();
}

EditStateStep EditStateFlow::tick() { return step(); }

// True when state or reason changed and every kEditStateRepeatS; the caller publishes then (this counts as published).
// A new maze_id always comes with a change of state: a scan shows rescanning first.
bool EditStateFlow::is_publish_due() {
  const double now_s = clock_();
  const msg::EditState current_state = state();
  const std::optional<msg::EditReason> current_reason = reason();
  if (has_published_ && current_state == published_state_ && current_reason == published_reason_ &&
      now_s - published_s_ < kEditStateRepeatS) {
    return false;
  }
  has_published_ = true;
  published_state_ = current_state;
  published_reason_ = current_reason;
  published_s_ = now_s;
  return true;
}

}  // namespace ondos::vision
