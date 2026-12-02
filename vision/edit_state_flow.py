"""EditStateFlow (#50): turns what EditDetector sees and how a maze scan ends into the vision/edit_state values.

It has no camera, bus or thread. VisionNode gives it the EditObservation of each check and the end of each maze scan,
and does what the returned EditStateStep says (start or cancel the scan, publish the fields).

Rules (section 5.5, IF-04):
- hand_present / occluded come from the detector at once, with its reason; a running automatic scan is cancelled.
- When an edit starts (hand_present / occluded after another state) the routes stop until a new scan is valid (C.8).
- 'clear' is only set after a valid scan (the automatic rescan or read_maze), never because the hand left.
- When the detector says a rescan is due, the flow asks for a scan and publishes 'rescanning'.
- A valid scan without a path to the exit is 'clear' with reason 'no_path'.
- After a failed scan there is no automatic retry: the state stays not clear with the reason of the failure until a
  new hand or occlusion starts a new edit, or the operator presses read_maze.
- Published on every change and again after EDIT_STATE_REPEAT_S (1 Hz).

ASSUMPTIONS (the design document is frozen; see #50):
- The state after a failed scan is 'occluded' with the failure reason (scan_invalid, scan_differs, exit_hidden,
  plate_not_level, markers_hidden): the maze could not be read, and any state but 'clear' pauses the game.
- Between a hand leaving and the rescan (the detector waits edit_clear_time_s) the last hand_present / occluded
  state is kept; at start-up that is occluded / markers_hidden.
- A scan from read_maze (begin_manual_scan) is not cancelled by the detector: the operator asked for it, and it
  must work also with edit_detection_enabled = false or a false hand alarm.
- maze_id is the maze of the last valid scan (None before the first one); it stays while a new edit is open.
"""
from __future__ import annotations

from collections.abc import Callable
from dataclasses import dataclass

from shared.bus import now_s
from vision.edit_detector import (REASON_MARKERS_HIDDEN, STATE_CLEAR, STATE_HAND_PRESENT, STATE_OCCLUDED,
                                  EditObservation)
from vision.maze_scan_path import ScanOutcome

STATE_RESCANNING = "rescanning"
REASON_NO_PATH = "no_path"
REASON_SCAN_INVALID = "scan_invalid"
EDIT_STATE_REPEAT_S = 1.0  # IF-04: "on every change + 1 Hz"

_WAITING = "waiting"  # an edit is open; the last hand_present / occluded state is kept
_SCANNING = "scanning"
_FAILED = "failed"
_CLEAR = "clear"


@dataclass(frozen=True)
class EditStateStep:
    """What VisionNode does after an update: start or cancel the scan, publish vision/edit_state.

    When start_scan is True, VisionNode also calls EditDetector.mark_scanned() at once (not at the end of the scan).
    stop_routes: an edit has started; plan/route stops until the next valid scan (C.8)."""

    start_scan: bool
    cancel_scan: bool
    is_publish_due: bool
    stop_routes: bool = False


class EditStateFlow:
    """Keeps the vision/edit_state fields (state, reason, maze_id) and says when to scan and when to publish."""

    def __init__(self, clock: Callable[[], float] = now_s) -> None:
        self._clock = clock
        self._phase = _WAITING
        self._is_manual_scan = False
        self._held = (STATE_OCCLUDED, REASON_MARKERS_HIDDEN)  # shown while waiting
        self._failure_reason: str | None = None
        self._has_path = True
        self._maze_id: str | None = None
        self._published: tuple | None = None
        self._published_s = 0.0

    @property
    def state(self) -> str:
        if self._phase == _CLEAR:
            return STATE_CLEAR
        if self._phase == _SCANNING:
            return STATE_RESCANNING
        if self._phase == _FAILED:
            return STATE_OCCLUDED
        return self._held[0]

    @property
    def reason(self) -> str | None:
        if self._phase == _CLEAR:
            return None if self._has_path else REASON_NO_PATH
        if self._phase == _SCANNING:
            return None
        if self._phase == _FAILED:
            return self._failure_reason
        return self._held[1]

    @property
    def maze_id(self) -> str | None:
        return self._maze_id

    @property
    def fields(self) -> dict:
        """The payload fields of vision/edit_state that the flow knows; VisionNode adds game_id."""
        return {"state": self.state, "maze_id": self._maze_id, "reason": self.reason}

    def update(self, observation: EditObservation) -> EditStateStep:
        """Use one check of the detector."""
        start_scan = cancel_scan = stop_routes = False
        if observation.state in (STATE_HAND_PRESENT, STATE_OCCLUDED):
            if not (self._phase == _SCANNING and self._is_manual_scan):
                cancel_scan = self._phase == _SCANNING
                stop_routes = self._phase != _WAITING  # once per edit; while waiting the routes are stopped already
                self._phase = _WAITING
                self._held = (observation.state, observation.reason)
        elif observation.is_rescan_due and self._phase in (_WAITING, _CLEAR):
            self._phase = _SCANNING
            self._is_manual_scan = False
            start_scan = True
        return EditStateStep(start_scan, cancel_scan, self._is_publish_due(), stop_routes)

    def begin_manual_scan(self) -> EditStateStep:
        """read_maze: the scan starts now, whatever the detector says."""
        self._phase = _SCANNING
        self._is_manual_scan = True
        return EditStateStep(start_scan=True, cancel_scan=False, is_publish_due=self._is_publish_due())

    def scan_finished(self, outcome: ScanOutcome, has_path: bool) -> EditStateStep:
        """The end of the running scan; has_path: the planner found a way from the start to the exit."""
        if self._phase != _SCANNING:
            return EditStateStep(False, False, self._is_publish_due())
        self._is_manual_scan = False
        if outcome.maze is None:
            self._phase = _FAILED
            self._failure_reason = outcome.reason or REASON_SCAN_INVALID  # a failed scan always shows a reason
        else:
            self._phase = _CLEAR
            self._maze_id = outcome.maze.maze_id
            self._has_path = has_path
        return EditStateStep(False, False, self._is_publish_due())

    def tick(self) -> EditStateStep:
        """Only the 1 Hz repeat, when no new observation is there."""
        return EditStateStep(False, False, self._is_publish_due())

    def _is_publish_due(self) -> bool:
        """True when state or reason changed and every EDIT_STATE_REPEAT_S; the caller publishes then (this counts as
        published). A new maze_id always comes with a change of state: a scan shows rescanning first."""
        now = self._clock()
        key = (self.state, self.reason)
        if key == self._published and now - self._published_s < EDIT_STATE_REPEAT_S:
            return False
        self._published, self._published_s = key, now
        return True
