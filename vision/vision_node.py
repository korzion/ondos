"""VisionNode (C.5): the main program of Vision.

Runs the frame loop, applies the game-state rules for Vision commands and publishes the
vision/* topics. The parts of the other Vision issues plug in at _process_frame (per-frame
parts) and at the command handlers (read_maze, calibrate_camera).
"""
from __future__ import annotations

import dataclasses
import logging
import queue
import threading
import time
from collections.abc import Callable
from pathlib import Path

import numpy as np

from shared import topics as T
from shared.bus import Bus, now_s
from shared.mazes import MazeGrid, Route
from shared.mazes.planning import UNREACHABLE_STEPS
from vision.ball_state import BallState
from vision.ball_tracker import BallTracker
from vision.board_calibrator import BoardCalibrator, NotCalibratedError
from vision.command_rules import is_command_allowed, is_vision_command
from vision.cpu_meter import CpuMeter
from vision.edit_monitor import EDIT_FRAME_SIZE_PX, EditMonitor
from vision.event_detector import EventDetector
from vision.frame_grabber import FrameGrabber
from vision.frame_stats import FrameStats, frame_age_ms
from vision.maze_scan_path import NO_MAZE_MATCH, DifferingWall, MazeScanPath, ScanOutcome
from vision.overlay_renderer import OverlayExtras, OverlayRenderer
from vision.overlay_window import OverlayWindow
from vision.path_planner import PathPlanner
from vision.vision_config import MARKER_COUNT
from vision.vision_variables import CONFIG_KEY, VisionVariables

log = logging.getLogger(__name__)

STATUS_PERIOD_S = 1.0        # vision/status is published at 1 Hz (IF-04)
CAMERA_LOST_TIMEOUT_S = 1.0  # no frame for 1 s: the camera is lost (C.8)
CAMERA_RETRY_PERIOD_S = 1.0  # a lost camera is opened again every 1 s (C.8)
# ASSUMPTION (#117): a start-up calibration that fails is tried again on a frame at least this long after the last try,
# so that a failing one neither blocks the loop nor fills the log. STARTING VALUE.
START_UP_CALIBRATION_RETRY_S = 1.0
# ASSUMPTION (#47): C.8 keeps publishing vision/ball while the camera is lost, but gives no rate. The lowest camera
# frame rate is used (C.4: 30 fps). STARTING VALUE.
LOST_CAMERA_BALL_PERIOD_S = 1.0 / 30.0
# ASSUMPTION (#47): frame_age_ms has no meaning without a frame, but the field cannot be null. 0 is sent.
NO_FRAME_AGE_MS = 0.0
NO_FRAME_WAIT_S = 0.01       # short pause when no frame came, so a missing camera does not use a full CPU core
ENVELOPE_FIELDS = frozenset({"timestamp_s", "seq", "version", "writer"})
DEFAULT_CAMERA_INDEX = 0  # the first USB camera; python -m vision passes the one of the start configuration
EXPOSURE_VARIABLES = frozenset({"exposure", "gain"})
FrameView = Callable[[np.ndarray, np.ndarray], None]  # (camera frame, its overlay), called for every frame
AUTO_RESCAN = "auto_rescan"  # internal commands of the frame loop, not cs/command values
CANCEL_SCAN = "cancel_scan"
STOP_ROUTES = "stop_routes"
# The Python Vision has no target selection (set_target is in the C++ Vision, #308), so its target is always the
# exit marker: target_cell = null in vision/maze, plan/distance_map and plan/route (IF-04, #268).
EXIT_MARKER_TARGET_CELL = None


class VisionNode:
    """Main program of Vision: runs the frame loop, applies the game-state rules and publishes vision/*."""

    def __init__(self, variables: VisionVariables, grabber: FrameGrabber, bus: Bus, calibrator: BoardCalibrator,
                 clip_dir: Path | None = None, path_planner: PathPlanner | None = None,
                 maze_scan_path: MazeScanPath | None = None, overlay_renderer: OverlayRenderer | None = None,
                 overlay_window: OverlayWindow | None = None, frame_view: FrameView | None = None,
                 camera_index: int = DEFAULT_CAMERA_INDEX) -> None:
        self._variables = variables
        self._grabber = grabber
        self._bus = bus
        self._clip_dir = clip_dir  # None = USB camera
        # Set at start (C.7, IF-03): a different camera means a restart of Vision, never a live change.
        self._camera_index = camera_index
        self._frame_stats = FrameStats()
        self._cpu_meter = CpuMeter()
        self._calibrator = calibrator
        self._ball_tracker = BallTracker(variables, calibrator)
        self._event_detector = EventDetector(variables)
        self._maze: MazeGrid | None = None  # the maze of the last valid scan; EventDetector needs it
        # The planner has no maze until a scan gives one; a planner with a maze can be given instead.
        self._path_planner = PathPlanner() if path_planner is None else path_planner
        self._maze_scan_path = maze_scan_path  # None: read_maze cannot scan (tests of other parts)
        self._maze_match = NO_MAZE_MATCH
        self._overlay_renderer = overlay_renderer  # None: no vision/image (tests of other parts)
        self._overlay_window = overlay_window  # None: no local window (python -m vision without --show)
        self._frame_view = frame_view  # None: no demo view (python -m vision without --side-by-side)
        self._next_image_s = 0.0
        # What the overlay shows besides the frame, the ball and the maze (OverlayExtras).
        self._distance_steps: list[list[int]] | None = None
        self._route_points_mm: tuple[tuple[float, float], ...] = ()
        self._differing_walls: tuple[DifferingWall, ...] = ()
        self._scan_failure_reason: str | None = None
        # vision/edit_state (5.5): the detector and the state flow run in their own thread (C.5); the scan they ask for
        # runs here, through the queue of commands.
        self._edit_monitor = EditMonitor(variables, calibrator.plate_size_mm, self._publish_edit_state,
                                         lambda: self._pending_commands.put(AUTO_RESCAN),
                                         lambda: self._pending_commands.put(CANCEL_SCAN),
                                         lambda: self._pending_commands.put(STOP_ROUTES),
                                         marker_corners_mm=calibrator.marker_corners_mm)
        self._has_seen_markers = False
        self._is_calibrated_once = False  # calibrate() ran, at start-up or by the command
        self._next_start_up_calibration_s = 0.0
        self._last_ball: BallState | None = None
        self._last_visible_ball: BallState | None = None  # where the ball was last seen, for no_path (#50)
        self._next_lost_ball_s = 0.0
        self._last_frame: np.ndarray | None = None
        self._game_state_lock = threading.Lock()
        self._game_state: dict | None = None
        # Bus callbacks run on the MQTT thread; camera and command work is handed to the frame loop
        # through these, so OpenCV is used from one thread only.
        self._pending_commands: queue.SimpleQueue[str] = queue.SimpleQueue()
        self._exposure_update_request = threading.Event()
        self._stop_request = threading.Event()
        self._command_handlers = {
            "read_maze": self._handle_read_maze,
            "calibrate_camera": self._handle_calibrate_camera,
            AUTO_RESCAN: self._start_maze_scan,  # internal: the edit state flow asks for it
            CANCEL_SCAN: self._cancel_maze_scan,  # internal: a hand came back during the scan
            STOP_ROUTES: self._stop_routes,  # internal: an edit started (hand_present / occluded)
        }
        self._last_frame_s: float | None = None
        self._last_open_attempt_s = 0.0
        self._next_status_s = 0.0

    # ------------------------------------------------------------ public (C.5)
    def run(self) -> None:
        """Connect to the bus, open the frame source and run the frame loop until stop() or the end of a clip."""
        self._subscribe()
        self._bus.connect()
        try:
            self._open_source()
            self._publish_variables_spec()
            self._edit_monitor.start()
            while not self._is_done():
                self._run_one_iteration()
        except KeyboardInterrupt:
            log.info("stopped by the user")
        finally:
            self._edit_monitor.stop()
            self._grabber.close()
            self._bus.close()
            if self._overlay_window is not None:
                self._overlay_window.close()

    def stop(self) -> None:
        """Ask the frame loop to end after the current iteration (safe from any thread)."""
        self._stop_request.set()

    def on_command(self, msg: dict) -> None:
        """cs/command: queue read_maze or calibrate_camera when the game state allows it; refuse it otherwise."""
        cmd = msg["cmd"]
        if not is_vision_command(cmd):
            return
        game_state = self._latest_game_state()
        if not is_command_allowed(cmd, game_state, now_s()):
            log.warning("%s refused in game state %s", cmd, game_state["state"])
            return
        self._pending_commands.put(cmd)

    def on_variables(self, msg: dict) -> None:
        """cs/variables/vision: check and apply the values, then republish the spec with the values in use."""
        requested = {name: value for name, value in msg.items() if name not in ENVELOPE_FIELDS}
        changed = set(self._variables.apply(requested))
        if changed & EXPOSURE_VARIABLES:
            self._exposure_update_request.set()
        self._publish_variables_spec()

    # ------------------------------------------------------------ bus
    def _subscribe(self) -> None:
        self._bus.subscribe(T.CS_COMMAND, lambda topic, msg, t_recv_s: self.on_command(msg))
        self._bus.subscribe(T.cs_variables(CONFIG_KEY), lambda topic, msg, t_recv_s: self.on_variables(msg))
        self._bus.subscribe(T.GAME_STATE, lambda topic, msg, t_recv_s: self._store_game_state(msg))

    def _store_game_state(self, msg: dict) -> None:
        with self._game_state_lock:
            self._game_state = msg

    def _latest_game_state(self) -> dict | None:
        with self._game_state_lock:
            return self._game_state

    def _publish_edit_state(self, fields: dict) -> None:
        """vision/edit_state: the fields of the state flow and the game_id of the current game (IF-04)."""
        game_state = self._latest_game_state()
        game_id = None if game_state is None else game_state["game_id"]
        self._bus.publish(T.VISION_EDIT_STATE, {**fields, "game_id": game_id})

    def _publish_variables_spec(self) -> None:
        self._bus.publish(T.variables_spec(CONFIG_KEY), self._variables.to_spec())

    def _publish_status_if_due(self, now: float) -> None:
        if now < self._next_status_s:
            return
        self._next_status_s = now + STATUS_PERIOD_S
        self._bus.publish(T.VISION_STATUS, self._build_status(now))

    def _build_status(self, now: float) -> dict:
        return {
            "fps_hz": self._frame_stats.fps_hz(now),
            "frame_age_ms": self._frame_stats.mean_frame_age_ms(now),
            "is_camera_ok": self._is_camera_ok(now),
            "is_calibrated": self._calibrator.is_calibrated,
            "markers_found": self._calibrator.markers_found,
            "reprojection_error_mm": self._calibrator.reprojection_error_mm,
            "maze_match": self._maze_match,
            "cpu_pct": self._cpu_meter.sample_pct(),
        }

    # ------------------------------------------------------------ frame source
    def _open_source(self) -> None:
        if self._clip_dir is None:
            self._open_camera()
            return
        if not self._grabber.open_clip(self._clip_dir):
            raise FileNotFoundError(f"cannot open the clip in {self._clip_dir}")

    def _open_camera(self) -> None:
        self._last_open_attempt_s = now_s()
        if not self._grabber.open(self._camera_index):
            log.warning("camera %s cannot be opened; retrying every %.0f s", self._camera_index, CAMERA_RETRY_PERIOD_S)
            return
        log.info("camera %s opened", self._camera_index)
        self._apply_exposure()

    def _apply_exposure(self) -> None:
        self._grabber.set_exposure(self._variables.get("exposure"), self._variables.get("gain"))

    def _is_camera_ok(self, now: float) -> bool:
        return self._last_frame_s is not None and now - self._last_frame_s < CAMERA_LOST_TIMEOUT_S

    def _is_done(self) -> bool:
        if self._stop_request.is_set():
            return True
        return self._clip_dir is not None and self._grabber.is_clip_finished()

    # ------------------------------------------------------------ frame loop
    def _run_one_iteration(self) -> None:
        self._apply_requested_settings()
        self._run_pending_commands()
        sample = self._grabber.read()
        if sample is None:
            self._handle_missing_frame()
        else:
            self._process_frame(*sample)
        self._publish_status_if_due(now_s())

    def _apply_requested_settings(self) -> None:
        if _take_request(self._exposure_update_request):
            self._apply_exposure()

    def _run_pending_commands(self) -> None:
        while not self._pending_commands.empty():
            self._command_handlers[self._pending_commands.get()]()

    def _process_frame(self, frame: np.ndarray, t_arrival_s: float) -> None:
        self._last_frame_s = t_arrival_s
        self._last_frame = frame
        self._calibrator.update(frame)
        self._calibrate_at_start_up(frame)
        # The per-frame parts plug in here, in the order of C.5: calibration, ball state, events,
        # edit state, then the route for this ball sample. A running maze scan comes right after the
        # calibration, so that a new maze and ball size already apply to the ball and route of this frame.
        self._feed_maze_scan(frame)
        ball = self._ball_tracker.update(frame, t_arrival_s)
        is_on_exit, events = self._detect_events(ball)
        self._publish_ball_sample(ball, frame_age_ms(t_arrival_s, now_s()), is_on_exit)
        self._publish_events(events)
        self._submit_edit_frame(frame, ball)
        self._frame_stats.record_frame(t_arrival_s, now_s())
        # Last, so that the overlay never delays vision/ball and plan/route (C-R2).
        self._publish_image_if_due(frame, ball, is_on_exit)
        self._show_frame_view(frame, ball, is_on_exit)

    def _handle_missing_frame(self) -> None:
        now = now_s()
        is_retry_due = now - self._last_open_attempt_s >= CAMERA_RETRY_PERIOD_S
        if self._clip_dir is None and not self._is_camera_ok(now) and is_retry_due:
            self._open_camera()
        self._publish_lost_ball_if_due(now)
        time.sleep(NO_FRAME_WAIT_S)

    # ------------------------------------------------------------ ball, events and route
    def _detect_events(self, ball: BallState) -> tuple[bool, list[dict]]:
        """is_on_exit and the wall hits of this ball sample; without a valid maze there is no exit and no wall."""
        if self._maze is None:
            return False, []
        return self._event_detector.update(ball, self._maze)

    def _publish_events(self, events: list[dict]) -> None:
        for event in events:
            self._bus.publish(T.VISION_EVENT, event)
        if events and self._overlay_renderer is not None:
            self._overlay_renderer.show_wall_hits(events)

    def _publish_ball_sample(self, ball: BallState, age_ms: float, is_on_exit: bool) -> None:
        """vision/ball for a ball sample whose frame is age_ms old, then the plan/route that answers it."""
        self._last_ball = ball
        if ball.is_visible:
            self._last_visible_ball = ball
        if self._calibrator.is_calibrated:
            self._has_seen_markers = True
        if not self._has_seen_markers:
            return  # IF-04: vision/ball is not published until the markers have been seen once
        ball_msg = self._bus.publish(T.VISION_BALL, _ball_fields(ball, age_ms, is_on_exit))
        self._publish_route(ball, ball_msg["seq"])

    def _publish_lost_ball_if_due(self, now: float) -> None:
        """C.8: while the camera is lost, vision/ball is still published, with is_visible = false."""
        # ASSUMPTION (#47): C.8 names a failed read() or no frame for 1 s. The camera counts as lost after
        # CAMERA_LOST_TIMEOUT_S, as in vision/status, so that one missing frame does not hide the ball. Until then
        # nothing is published.
        if self._is_camera_ok(now) or self._last_ball is None or now < self._next_lost_ball_s:
            return
        # The next time follows the planned one, not this late one, so the mean rate is right although the loop
        # only looks every NO_FRAME_WAIT_S. Only after a pause of a period or more the times start again from now.
        is_on_schedule = now - self._next_lost_ball_s < LOST_CAMERA_BALL_PERIOD_S
        self._next_lost_ball_s = (self._next_lost_ball_s if is_on_schedule else now) + LOST_CAMERA_BALL_PERIOD_S
        # a ball that is not visible is never on the exit (IF-04)
        self._publish_ball_sample(_lost_ball(self._last_ball), NO_FRAME_AGE_MS, is_on_exit=False)

    def _publish_route(self, ball: BallState, ball_seq: int) -> None:
        """plan/route for the ball sample that was published as vision/ball with this seq."""
        maze_id = self._path_planner.maze_id
        self._route_points_mm = ()
        if maze_id is None:
            # ASSUMPTION (#47): plan/route is published "while a valid maze exists" and its maze_id cannot be null,
            # so nothing is published without a maze. Its readers then see the route missing.
            return
        route = self._path_planner.route(ball)
        self._route_points_mm = route.target_points_mm
        self._bus.publish(T.PLAN_ROUTE, _route_fields(route, maze_id, ball_seq))

    # ------------------------------------------------------------ overlay (vision/image)
    def _publish_image_if_due(self, frame: np.ndarray, ball: BallState, is_on_exit: bool) -> None:
        """vision/image at image_rate_hz (0 = off), also shown in the local window when there is one."""
        rate_hz = self._variables.get("image_rate_hz")
        now = now_s()
        if self._overlay_renderer is None or rate_hz <= 0 or now < self._next_image_s:
            return
        period_s = 1.0 / rate_hz
        # As for the lost ball: the next time follows the planned one, so the mean rate is right.
        is_on_schedule = now - self._next_image_s < period_s
        self._next_image_s = (self._next_image_s if is_on_schedule else now) + period_s
        image = self._overlay_renderer.draw(frame, ball, self._maze, self._overlay_extras(is_on_exit))
        self._bus.publish(T.VISION_IMAGE, self._overlay_renderer.encode(image))
        if self._overlay_window is not None:
            self._overlay_window.show(image)

    def _show_frame_view(self, frame: np.ndarray, ball: BallState, is_on_exit: bool) -> None:
        """The demo view gets every frame with its overlay; vision/image and the window keep image_rate_hz.

        ASSUMPTION: not in the C.5 table; for the Dec 4 demo (python -m vision --side-by-side), where the camera
        frame is shown next to what Vision makes of it. Without a frame_view nothing is drawn here; with one, a frame
        whose vision/image is due is drawn a second time (about 1 ms)."""
        if self._frame_view is None or self._overlay_renderer is None:
            return
        self._frame_view(frame, self._overlay_renderer.draw(frame, ball, self._maze, self._overlay_extras(is_on_exit)))

    def _overlay_extras(self, is_on_exit: bool) -> OverlayExtras:
        return OverlayExtras(route_points_mm=self._route_points_mm, distance_steps=self._distance_steps,
                             is_on_exit=is_on_exit, differing_walls=self._differing_walls,
                             scan_failure_reason=self._scan_failure_reason)

    # ------------------------------------------------------------ edit state
    def _submit_edit_frame(self, frame: np.ndarray, ball: BallState) -> None:
        """Give the edit detector a rectified copy of this frame when one is due (edit_rate_hz)."""
        now = now_s()
        if not self._edit_monitor.is_frame_due(now):
            return
        ball_xy_mm = (ball.x_mm, ball.y_mm) if ball.is_visible else None
        try:
            rectified = self._calibrator.rectify(frame, EDIT_FRAME_SIZE_PX)
        except NotCalibratedError:
            rectified = None  # no pixel -> board mapping: the detector counts it as hidden markers
        markers_found = self._calibrator.markers_found if rectified is not None else 0
        self._edit_monitor.submit(rectified, markers_found, ball_xy_mm, now)

    # ------------------------------------------------------------ maze scan
    def _start_maze_scan(self, is_manual: bool = False) -> None:
        """Begin the scan path of read_maze (is_manual) and of the automatic rescan (5.5); it runs on the next
        frames."""
        if self._maze_scan_path is None:
            log.warning("no maze scan path: the maze cannot be read")
            return
        if is_manual:
            self._edit_monitor.begin_manual_scan()
        self._maze_scan_path.start()

    def _stop_routes(self) -> None:
        """C.8: "Hand in the playfield -> ... routes stop until a new scan is valid." The maze stays for the events
        (exit, wall hits); the next valid scan builds the planner again, with the same maze_id when no wall moved."""
        self._path_planner.invalidate()
        self._distance_steps = None
        self._route_points_mm = ()

    def _cancel_maze_scan(self) -> None:
        if self._maze_scan_path is not None:
            self._maze_scan_path.cancel()

    def _feed_maze_scan(self, frame: np.ndarray) -> ScanOutcome | None:
        """Give a running scan this frame; once it has ended, use its outcome and return it, else None."""
        if self._maze_scan_path is None:
            return None
        outcome = self._maze_scan_path.feed(frame)
        if outcome is not None:
            self._use_scan_outcome(outcome)
        return outcome

    def _use_scan_outcome(self, outcome: ScanOutcome) -> None:
        """Publish the maze of a valid scan; after a failed one no route of the old maze is used (C-R8).

        The edit state flow gets the end of the scan either way."""
        self._maze_match = outcome.maze_match
        self._maze = outcome.maze
        self._differing_walls = outcome.differing_walls
        self._scan_failure_reason = outcome.reason
        if outcome.maze is None:
            self._path_planner.invalidate()
            self._distance_steps = None
            self._edit_monitor.scan_finished(outcome, has_path=True)
            return
        maze = outcome.maze
        steps = self._path_planner.build(maze)
        self._distance_steps = steps
        self._bus.publish(T.VISION_MAZE, _maze_fields(maze, outcome.source))
        self._bus.publish(T.PLAN_DISTANCE_MAP, {"maze_id": maze.maze_id, "rows": maze.rows, "cols": maze.cols,
                                                "target_cell": EXIT_MARKER_TARGET_CELL, "steps": steps})
        self._ball_tracker.set_ball_diameter_mm(maze.ball_diameter_mm)
        self._edit_monitor.set_maze(maze)
        has_path = _has_path(maze, steps, self._last_visible_ball_cell(maze))
        self._edit_monitor.scan_finished(outcome, has_path=has_path)
        log.info("maze %s published (source %s, maze_match %s)", maze.maze_id, outcome.source, outcome.maze_match)

    def _last_visible_ball_cell(self, maze: MazeGrid) -> tuple[int, int] | None:
        """Cell of the new maze where the ball was last seen; None before the ball has been seen."""
        ball = self._last_visible_ball
        return None if ball is None else maze.cell_of(ball.x_mm, ball.y_mm)

    def _calibrate_at_start_up(self, frame: np.ndarray) -> None:
        """IF-04: "Vision also runs it once by itself at start-up." On the first frame with all 4 markers; a failed try
        is logged and repeated on a later frame, without blocking the loop."""
        now = now_s()
        if self._is_calibrated_once or now < self._next_start_up_calibration_s:
            return
        if self._calibrator.markers_found != MARKER_COUNT:
            return
        self._next_start_up_calibration_s = now + START_UP_CALIBRATION_RETRY_S
        if self._calibrate(frame, "start-up calibration"):
            self._is_calibrated_once = True

    def _calibrate(self, frame: np.ndarray, name: str) -> bool:
        """calibrate() on this frame; False (and a warning) when it fails."""
        try:
            error_mm, camera_height_mm = self._calibrator.calibrate(frame)
        except NotCalibratedError as error:
            log.warning("%s failed: %s", name, error)
            return False
        log.info("%s done: reprojection_error_mm=%.2f camera_height_mm=%.0f", name, error_mm, camera_height_mm)
        return True

    # ------------------------------------------------------------ commands
    def _handle_read_maze(self) -> None:
        self._start_maze_scan(is_manual=True)

    def _handle_calibrate_camera(self) -> None:
        if self._last_frame is None:
            log.warning("calibrate_camera accepted, but there is no frame yet")
            return
        if self._calibrate(self._last_frame, "calibrate_camera"):
            self._is_calibrated_once = True


def _ball_fields(ball: BallState, age_ms: float, is_on_exit: bool) -> dict:
    """Fields of vision/ball for a ball sample whose frame is age_ms old (IF-04)."""
    return {
        "x_mm": ball.x_mm,
        "y_mm": ball.y_mm,
        "vx_mm_s": ball.vx_mm_s,
        "vy_mm_s": ball.vy_mm_s,
        "is_visible": ball.is_visible,
        "is_predicted": ball.is_predicted,
        "is_on_exit": is_on_exit,
        "frame_age_ms": age_ms,
        "meas_x_mm": ball.meas_x_mm,
        "meas_y_mm": ball.meas_y_mm,
    }


def _maze_fields(maze: MazeGrid, source: str) -> dict:
    """Fields of vision/maze: the maze file fields and where the maze came from (IF-04)."""
    return {
        "maze_id": maze.maze_id,
        "cell_size_mm": maze.cell_size_mm,
        "rows": maze.rows,
        "cols": maze.cols,
        "origin_x_mm": maze.origin_x_mm,
        "origin_y_mm": maze.origin_y_mm,
        "walls": [list(row_flags) for row_flags in maze.walls],
        "wall_thickness_mm": maze.wall_thickness_mm,
        "wall_height_mm": maze.wall_height_mm,
        "start_cell": _cell_fields(maze.start_cell),
        "exit_cell": _cell_fields(maze.exit_cell),
        "exit_x_mm": maze.exit_x_mm,
        "exit_y_mm": maze.exit_y_mm,
        "exit_radius_mm": maze.exit_radius_mm,
        "target_cell": EXIT_MARKER_TARGET_CELL,
        "ball_diameter_mm": maze.ball_diameter_mm,
        "source": source,
    }


def _has_path(maze: MazeGrid, steps: list[list[int]] | None, ball_cell: tuple[int, int] | None) -> bool:
    """False when the maze has no path to the exit (edit_state reason no_path, C-R8 "closing the exit gives no_path").

    ASSUMPTION (#50): the design gives no rule for "a valid maze without a path". It is read, in this order, from the
    cell where the ball was last seen (as plan/route does), from the start cell, and, when there is neither (a scanned
    maze has no start cell, IF-04), as "no cell other than the exit cell reaches the exit"."""
    if steps is None:
        return True  # no distance map: the planner has no maze, plan/route is invalid anyway
    cell = ball_cell if ball_cell is not None else maze.start_cell
    if cell is not None:
        return steps[cell[0]][cell[1]] != UNREACHABLE_STEPS
    return any(steps[row][col] != UNREACHABLE_STEPS
               for row in range(maze.rows) for col in range(maze.cols) if (row, col) != maze.exit_cell)


def _cell_fields(cell: tuple[int, int] | None) -> dict | None:
    return None if cell is None else {"row": cell[0], "col": cell[1]}


def _lost_ball(last_ball: BallState) -> BallState:
    """The ball while the camera is lost: not visible and at rest, at its last known position (IF-04)."""
    return dataclasses.replace(last_ball, vx_mm_s=0.0, vy_mm_s=0.0, is_visible=False, is_predicted=False,
                               meas_x_mm=None, meas_y_mm=None)


def _route_fields(route: Route, maze_id: str, ball_seq: int) -> dict:
    """Fields of plan/route for a route on the maze maze_id, answering the vision/ball message ball_seq (IF-04)."""
    return {
        "maze_id": maze_id,
        "target_cell": EXIT_MARKER_TARGET_CELL,
        "ball_seq": ball_seq,
        "status": route.status,
        "ball_cell": _cell_fields(route.ball_cell),
        "target_points_mm": [[x_mm, y_mm] for x_mm, y_mm in route.target_points_mm],
        "distance_to_exit_cells": route.distance_to_exit_cells,
    }


def _take_request(request: threading.Event) -> bool:
    """True once for each time the request was set."""
    if not request.is_set():
        return False
    request.clear()
    return True
