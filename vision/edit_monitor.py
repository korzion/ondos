"""EditMonitor (#50): runs EditDetector and EditStateFlow in their own thread and gives vision/edit_state its fields.

C.5: the detector works on a 160 x 120 rectified copy at edit_rate_hz in its own thread, so that ball tracking keeps
its frame rate. The frame loop of VisionNode hands over a copy when one is due (is_frame_due, submit); this thread
checks it, lets EditStateFlow decide, and publishes through the function it was given. The frame loop is told what to
do with the maze scan and the routes through three more functions (request_scan, cancel_scan, stop_routes); they only
queue the work, so that the scan and the path planner are only used in the frame loop (OpenCV from one thread only).

ASSUMPTIONS (#50):
- The rectified copy is made in the frame loop (one warp of 160 x 120 pixels at edit_rate_hz) and the detector and the
  flow run in this thread: BoardCalibrator is not shared with it.
- The detector keeps the walls and the exit of the last VALID maze as its mask (set_maze); a failed scan does not
  remove it, so the exit marker is not taken for a hand.
- Without frames (camera lost) the state is still repeated every second (IF-04: change + 1 Hz).
"""
from __future__ import annotations

import logging
import threading
from collections.abc import Callable, Sequence

import numpy as np

from shared.bus import now_s
from shared.mazes import MazeGrid
from vision.edit_detector import EditDetector
from vision.edit_state_flow import EDIT_STATE_REPEAT_S, EditStateFlow
from vision.maze_scan_path import ScanOutcome
from vision.vision_variables import VisionVariables

log = logging.getLogger(__name__)

EDIT_FRAME_SIZE_PX = (160, 120)  # (width, height) of the rectified copy (C.5)
WAKE_PERIOD_S = EDIT_STATE_REPEAT_S / 2  # the thread looks at least this often, so the 1 Hz repeat is on time
EMPTY_FRAME = np.zeros((EDIT_FRAME_SIZE_PX[1], EDIT_FRAME_SIZE_PX[0]), dtype=np.uint8)  # when no markers are seen
STOP_WAIT_S = 2.0


class EditMonitor:
    """The edit detection of VisionNode: one thread, the detector and the state flow behind one lock."""

    def __init__(self, variables: VisionVariables, plate_size_mm: tuple[float, float],
                 publish: Callable[[dict], None], request_scan: Callable[[], None],
                 cancel_scan: Callable[[], None], stop_routes: Callable[[], None],
                 clock: Callable[[], float] = now_s, marker_corners_mm: Sequence[np.ndarray] = ()) -> None:
        """marker_corners_mm: the marker squares EditDetector ignores (BoardCalibrator.marker_corners_mm)."""
        self._variables = variables
        self._publish = publish  # gets the fields state, maze_id and reason of vision/edit_state
        self._request_scan = request_scan  # an automatic rescan starts (runs on the frame loop)
        self._cancel_scan = cancel_scan  # a running automatic scan is cancelled (runs on the frame loop)
        self._stop_routes = stop_routes  # an edit started: no plan/route until a new scan is valid (frame loop)
        self._detector = EditDetector(variables, plate_size_mm, clock, marker_corners_mm)
        self._flow = EditStateFlow(clock)
        self._lock = threading.Lock()
        self._pending: tuple[np.ndarray, int, tuple[float, float] | None] | None = None
        self._last_submit_s = float("-inf")  # used by the frame loop only
        self._wake = threading.Event()
        self._stop_request = threading.Event()
        self._thread: threading.Thread | None = None

    # ------------------------------------------------------------ the frame loop
    def is_frame_due(self, now: float) -> bool:
        """True when a new copy is due: the detector runs at edit_rate_hz."""
        return now - self._last_submit_s >= 1.0 / self._variables.get("edit_rate_hz")

    def submit(self, rectified: np.ndarray | None, markers_found: int, ball_xy_mm: tuple[float, float] | None,
               now: float) -> None:
        """Hand over the rectified copy of this frame (None without a pixel -> board mapping: markers_found = 0)."""
        self._last_submit_s = now
        frame = EMPTY_FRAME if rectified is None else rectified
        with self._lock:
            self._pending = (frame, markers_found, ball_xy_mm)
        self._wake.set()

    def set_maze(self, maze: MazeGrid) -> None:
        """The maze of the last valid scan."""
        with self._lock:
            self._detector.set_maze(maze)

    def begin_manual_scan(self) -> None:
        """read_maze: the flow shows rescanning; the caller starts the scan."""
        with self._lock:
            step = self._flow.begin_manual_scan()
            self._detector.mark_scanned()
            if step.is_publish_due:
                self._publish(self._flow.fields)

    def scan_finished(self, outcome: ScanOutcome, has_path: bool) -> None:
        """The end of the scan that is running, valid or not."""
        with self._lock:
            step = self._flow.scan_finished(outcome, has_path)
            if step.is_publish_due:
                self._publish(self._flow.fields)

    # ------------------------------------------------------------ the thread
    def start(self) -> None:
        """Publish the first state (retained, so a late reader has one) and start the thread."""
        with self._lock:
            if self._flow.tick().is_publish_due:
                self._publish(self._flow.fields)
        self._thread = threading.Thread(target=self._run, name="edit-monitor", daemon=True)
        self._thread.start()

    def stop(self) -> None:
        self._stop_request.set()
        self._wake.set()
        if self._thread is not None:
            self._thread.join(timeout=STOP_WAIT_S)

    def process_pending(self) -> None:
        """One round of the thread: use the newest copy if there is one, publish if it is due."""
        with self._lock:
            pending, self._pending = self._pending, None
            if pending is None:
                step = self._flow.tick()
            else:
                frame, markers_found, ball_xy_mm = pending
                step = self._flow.update(self._detector.update(frame, markers_found, ball_xy_mm))
                if step.start_scan:
                    self._detector.mark_scanned()  # at the start of the scan, not at its end (review of #178)
            if step.is_publish_due:
                self._publish(self._flow.fields)
        if step.start_scan:
            self._request_scan()
        if step.cancel_scan:
            self._cancel_scan()
        if step.stop_routes:
            self._stop_routes()

    def _run(self) -> None:
        while not self._stop_request.is_set():
            self._wake.wait(timeout=WAKE_PERIOD_S)
            self._wake.clear()
            try:
                self.process_pending()
            except Exception:  # the thread must not end: a missing edit_state would pause the game for good
                log.exception("the edit check failed; it is tried again with the next frame")
