// EditStateFlow of C · Vision (#50): turns what EditDetector sees and how a maze scan ends into vision/edit_state.
//
// It has no camera, bus or thread. EditMonitor gives it the EditObservation of each check and the end of each maze
// scan, and does what the returned EditStateStep says (start or cancel the scan, stop the routes, publish).
//
// Rules (section 5.5, IF-04), as in vision/edit_state_flow.py:
// - hand_present / occluded come from the detector at once, with its reason; a running automatic scan is cancelled.
// - When an edit starts (hand_present / occluded after another state) the routes stop until a new scan is valid (C.8).
// - clear is only set after a valid scan (the automatic rescan or read_maze), never because the hand left.
// - When the detector says a rescan is due, the flow asks for a scan and publishes rescanning.
// - A valid scan without a path to the exit is clear with reason no_path.
// - After a failed scan there is no automatic retry: the state stays not clear with the reason of the failure until a
//   new hand or occlusion starts a new edit, or the operator presses read_maze.
// - Published on every change and again after kEditStateRepeatS (1 Hz).
//
// ASSUMPTIONS (the design document is frozen; see #50):
// - The state after a failed scan is occluded with the failure reason (scan_invalid, scan_differs, exit_hidden,
//   plate_not_level, markers_hidden): the maze could not be read, and any state but clear pauses the game.
// - Between a hand leaving and the rescan (the detector waits edit_clear_time_s) the last hand_present / occluded
//   state is kept; at start-up that is occluded / markers_hidden.
// - A scan from read_maze (begin_manual_scan) is not cancelled by the detector: the operator asked for it, and it must
//   work also with edit_detection_enabled = false or a false hand alarm.
// - maze_id is the maze of the last valid scan (none before the first one); it stays while a new edit is open.
// - The end of a scan comes as scan_succeeded / scan_failed instead of Python's ScanOutcome (#305): the flow only needs
//   the maze_id, the failure reason and has_path.
#pragma once

#include <optional>
#include <string>

#include "ondos/generated/messages.h"
#include "ondos/vision/edit_detector.h"

namespace ondos::vision {

constexpr double kEditStateRepeatS = 1.0;  // IF-04: "on every change + 1 Hz"

// What EditMonitor does after a step: start or cancel the scan, stop the routes, publish vision/edit_state.
struct EditStateStep {
  bool start_scan = false;  // EditDetector::mark_scanned() is called at once (not at the end of the scan)
  bool cancel_scan = false;
  bool is_publish_due = false;
  bool stop_routes = false;  // an edit has started: plan/route stops until the next valid scan (C.8)
};

// Keeps the vision/edit_state fields (state, reason, maze_id) and says when to scan and when to publish.
class EditStateFlow {
 public:
  explicit EditStateFlow(EditDetector::Clock clock);

  [[nodiscard]] msg::EditState state() const;
  [[nodiscard]] std::optional<msg::EditReason> reason() const;
  [[nodiscard]] const std::optional<std::string>& maze_id() const;
  // The payload fields of vision/edit_state that the flow knows; VisionNode adds game_id.
  [[nodiscard]] msg::VisionEditState fields() const;

  // Uses one check of the detector.
  EditStateStep update(const EditObservation& observation);
  // read_maze: the scan starts now, whatever the detector says.
  EditStateStep begin_manual_scan();
  // The end of the running scan: a valid maze, has_path when the planner found a way from the start to the exit.
  EditStateStep scan_succeeded(const std::string& maze_id, bool has_path);
  // Another target was selected on the current maze (#308): clear shows no_path when it cannot be reached. In any other
  // state nothing changes, because the next valid scan says whether there is a path.
  EditStateStep target_changed(bool has_path);
  // The end of the running scan without a valid maze; without a reason it shows scan_invalid.
  EditStateStep scan_failed(std::optional<msg::EditReason> reason);
  // Only the 1 Hz repeat, when no new observation is there.
  EditStateStep tick();

 private:
  enum class Phase { kWaiting, kScanning, kFailed, kClear };  // kWaiting: an edit is open, the last state is kept

  [[nodiscard]] bool is_publish_due();
  [[nodiscard]] EditStateStep step() { return {false, false, is_publish_due(), false}; }

  EditDetector::Clock clock_;
  Phase phase_ = Phase::kWaiting;
  bool is_manual_scan_ = false;
  msg::EditState held_state_ = msg::EditState::kOccluded;  // shown while waiting
  std::optional<msg::EditReason> held_reason_ = msg::EditReason::kMarkersHidden;
  msg::EditReason failure_reason_ = msg::EditReason::kScanInvalid;
  bool has_path_ = true;
  std::optional<std::string> maze_id_;
  bool has_published_ = false;
  msg::EditState published_state_ = msg::EditState::kOccluded;
  std::optional<msg::EditReason> published_reason_;
  double published_s_ = 0.0;
};

}  // namespace ondos::vision
