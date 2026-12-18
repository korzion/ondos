"""VisionNode with a fake bus and a fake frame source (no broker, no camera)."""
from __future__ import annotations

import dataclasses
import logging
import threading
import time

import cv2
import numpy as np
import pytest

from shared import topics as T
from shared.bus import now_s
from shared.interfaces import validate
from vision.board_calibrator import LAST_HOMOGRAPHY_HOLD_FRAMES, BoardCalibrator, NotCalibratedError
from vision.maze_scan_path import NO_MAZE_MATCH, SOURCE_FILE_CHECKED, SOURCE_SCAN, ScanOutcome
from vision.overlay_renderer import IMAGE_WIDTH_PX, OverlayRenderer
from vision.path_planner import PathPlanner
from vision.tests.message_helpers import with_envelope
from vision.tests.test_board_calibrator import board_to_pixel_matrix, draw_frame
from vision.tests.test_ball_tracker import (
    BALL_DIAMETER_MM,
    POSITION_TOLERANCE_MM,
    ROLLING_END_MM,
    ROLLING_SPEED_MM_S,
    ball_variables,
    rolling_ball,
    scene,
)
from vision.tests.test_path_planner import example_maze, planner_with_example_maze
from vision.edit_monitor import EditMonitor
from vision.edit_state_flow import EDIT_STATE_REPEAT_S
from vision.vision_config import load_vision_config
from vision.vision_node import (CAMERA_LOST_TIMEOUT_S, CAMERA_RETRY_PERIOD_S, DEFAULT_CAMERA_INDEX, VisionNode,
                                _has_path)
from vision.vision_variables import CONFIG_KEY, VisionVariables

SPEC_TOPIC = T.variables_spec(CONFIG_KEY)
VARIABLES_TOPIC = T.cs_variables(CONFIG_KEY)
FRAME_PERIOD_S = 1.0 / 30.0
STARTUP_WAIT_S = 0.3
MAX_FRAME_AGE_MS = 100.0  # the range of frame_age_ms in vision/ball (IF-04)
ARRIVAL_DELAY_S = 0.02  # the frames of play_clip() are this old when Vision gets them
GREY = 128
NORTH_OF_START_MM = (-20.0, 20.0)  # centre of cell {row 1, col 0} of the example maze, 2 steps from the exit
READ_MAZE_FIELDS = {"cmd": "read_maze", "mode": None, "file": None, "speed": None}
CALIBRATE_CAMERA_FIELDS = {"cmd": "calibrate_camera", "mode": None, "file": None, "speed": None}
EXAMPLE_STEPS = [[3, 0], [2, 1]]  # the distance map of the example maze
# The example maze with a wall between the exit cell {0, 1} and {1, 1}: no other cell reaches the exit.
CLOSED_EXIT_WALLS = ((14, 15), (9, 7))
CLOSED_EXIT_STEPS = [[-1, 0], [-1, -1]]
STATUS_WAIT_FRAMES = 40  # more than STATUS_PERIOD_S of frames, so a vision/status follows the scan


class FakeBus:
    """Records what VisionNode publishes and checks every message against its schema, like the shared Bus."""

    def __init__(self) -> None:
        self.published: list[tuple[str, dict]] = []
        self.callbacks: dict[str, list] = {}
        self.is_closed = False
        self._seq: dict[str, int] = {}
        self._lock = threading.Lock()

    def subscribe(self, pattern: str, callback) -> None:
        self.callbacks.setdefault(pattern, []).append(callback)

    def connect(self) -> None:
        pass

    def close(self) -> None:
        self.is_closed = True

    def publish(self, topic: str, fields: dict | bytes) -> dict | bytes:
        with self._lock:
            seq = self._seq.get(topic, 0)
            self._seq[topic] = seq + 1
        is_json = T.topic_info(topic)["payload"] == "json"  # vision/image is raw JPEG, without an envelope
        msg = with_envelope(topic, fields, writer="vision", seq=seq) if is_json else fields
        validate(topic, msg)
        with self._lock:
            self.published.append((topic, msg))
        return msg

    def deliver(self, topic: str, fields: dict, writer: str, timestamp_s: float | None = None) -> None:
        msg = with_envelope(topic, fields, writer=writer, timestamp_s=timestamp_s)
        for callback in self.callbacks[topic]:
            callback(topic, msg, now_s())

    def messages(self, topic: str) -> list[dict]:
        with self._lock:
            return [msg for published_topic, msg in self.published if published_topic == topic]


class FakeGrabber:
    """A camera that gives frames at 30 Hz, or one that cannot be opened."""

    def __init__(self, can_open: bool = True, clip_frame_count: int | None = None,
                 clip_frames: list[np.ndarray | None] | None = None, arrival_delay_s: float = 0.0) -> None:
        self.can_open = can_open
        self.opened_indexes: list[int] = []
        self.exposures: list[tuple[float, float]] = []
        self.is_closed = False
        # The frames that read() gives, in order; None is a read without a frame. Black frames when not given.
        self._clip_frames = list(clip_frames or [])
        self._clip_frames_left = clip_frame_count if clip_frames is None else len(clip_frames)
        self._arrival_delay_s = arrival_delay_s  # how long a frame has been on the laptop when read() gives it
        self._is_open = False

    def open(self, camera_index: int) -> bool:
        self.opened_indexes.append(camera_index)
        self._is_open = self.can_open
        return self.can_open

    def open_clip(self, clip_dir) -> bool:
        self._is_open = True
        return True

    def read(self):
        if not self._is_open or self.is_clip_finished():
            return None
        time.sleep(FRAME_PERIOD_S)
        if self._clip_frames_left is not None:
            self._clip_frames_left -= 1
        frame = self._clip_frames.pop(0) if self._clip_frames else np.zeros((48, 64, 3), dtype=np.uint8)
        return None if frame is None else (frame, now_s() - self._arrival_delay_s)

    def set_exposure(self, exposure: float, gain: float) -> None:
        self.exposures.append((exposure, gain))

    def is_clip_finished(self) -> bool:
        return self._clip_frames_left is not None and self._clip_frames_left <= 0

    def close(self) -> None:
        self.is_closed = True


def make_calibrator() -> BoardCalibrator:
    return BoardCalibrator(load_vision_config())


def game_state_fields(state: str) -> dict:
    return {"state": state, "mode": "glove", "game_id": None, "maze_id": None, "elapsed_s": 0.0, "cell": None,
            "distance_to_exit_cells": None, "progress_pct": 0.0, "result": "none"}


class FakeScanPath:
    """A maze scan path that gives these outcomes, one for each frame it is fed (None = still running).

    Once they are used up a started scan keeps running."""

    def __init__(self, *outcomes: ScanOutcome | None) -> None:
        self.start_count = 0
        self.cancel_count = 0
        self.fed_frame_count = 0
        self._outcomes = list(outcomes)
        self._is_running = False

    def start(self) -> None:
        self.start_count += 1
        self._is_running = True

    def cancel(self) -> None:
        self.cancel_count += 1
        self._is_running = False

    def feed(self, frame: np.ndarray) -> ScanOutcome | None:
        if not self._is_running:
            return None
        self.fed_frame_count += 1
        outcome = self._outcomes.pop(0) if self._outcomes else None
        self._is_running = outcome is None
        return outcome


@pytest.fixture
def running_node():
    """Start a VisionNode in a thread; the test gets (node, bus, grabber) and the node is stopped afterwards."""
    started = []

    def start(grabber: FakeGrabber, maze_scan_path: FakeScanPath | None = None,
              camera_index: int = DEFAULT_CAMERA_INDEX):
        bus = FakeBus()
        node = VisionNode(VisionVariables.load(), grabber, bus, make_calibrator(), maze_scan_path=maze_scan_path,
                          camera_index=camera_index)
        thread = threading.Thread(target=node.run, daemon=True)
        thread.start()
        started.append((node, thread))
        time.sleep(STARTUP_WAIT_S)
        return node, bus

    yield start
    for node, thread in started:
        node.stop()
        thread.join(timeout=2)


def test_spec_and_status_are_published_at_start(running_node):
    grabber = FakeGrabber()
    _, bus = running_node(grabber)
    assert bus.messages(SPEC_TOPIC)
    status = bus.messages(T.VISION_STATUS)
    assert status and status[0]["is_calibrated"] is False and status[0]["maze_match"] == "none"
    assert grabber.opened_indexes == [0] and grabber.exposures


def test_status_shows_a_working_camera(running_node):
    _, bus = running_node(FakeGrabber())
    time.sleep(1.0)
    latest = bus.messages(T.VISION_STATUS)[-1]
    assert latest["is_camera_ok"] is True and latest["fps_hz"] > 0


def test_variables_change_republishes_the_clamped_spec(running_node):
    _, bus = running_node(FakeGrabber())
    bus.deliver(VARIABLES_TOPIC, {"lost_timeout_ms": 999_999}, writer="cs_app")
    time.sleep(0.2)
    entries = {entry["name"]: entry for entry in bus.messages(SPEC_TOPIC)[-1]["variables"]}
    assert entries["lost_timeout_ms"]["value"] == entries["lost_timeout_ms"]["max"]


def test_camera_index_is_set_at_start_and_never_changed_live(running_node):
    grabber = FakeGrabber()
    _, bus = running_node(grabber, camera_index=2)
    # The real bus already drops this message (the schema no longer has the name); the node must ignore it too.
    bus.deliver(VARIABLES_TOPIC, {"camera_index": 1}, writer="cs_app")
    time.sleep(0.2)
    names = {entry["name"] for entry in bus.messages(SPEC_TOPIC)[-1]["variables"]}
    assert "camera_index" not in names
    assert grabber.opened_indexes == [2]


def test_lost_camera_is_reported_and_retried(running_node):
    grabber = FakeGrabber(can_open=False)
    _, bus = running_node(grabber, camera_index=2)
    time.sleep(CAMERA_RETRY_PERIOD_S + 0.2)
    assert all(msg["is_camera_ok"] is False for msg in bus.messages(T.VISION_STATUS))
    assert len(grabber.opened_indexes) >= 2 and set(grabber.opened_indexes) == {2}


def test_read_maze_is_refused_while_playing(running_node, caplog):
    scan_path = FakeScanPath()
    _, bus = running_node(FakeGrabber(), scan_path)
    with caplog.at_level(logging.WARNING):
        bus.deliver(T.GAME_STATE, game_state_fields("playing"), writer="game_manager")
        bus.deliver(T.CS_COMMAND, READ_MAZE_FIELDS, writer="cs_app")
        time.sleep(0.2)
    assert "read_maze refused" in caplog.text
    assert scan_path.start_count == 0


def test_read_maze_is_accepted_without_game_state(running_node):
    scan_path = FakeScanPath()
    _, bus = running_node(FakeGrabber(), scan_path)
    bus.deliver(T.CS_COMMAND, READ_MAZE_FIELDS, writer="cs_app")
    time.sleep(0.2)
    assert scan_path.start_count == 1 and scan_path.fed_frame_count > 0


def test_node_stops_at_the_end_of_a_clip(tmp_path):
    bus, grabber = FakeBus(), FakeGrabber(clip_frame_count=3)
    node = VisionNode(VisionVariables.load(), grabber, bus, make_calibrator(), clip_dir=tmp_path)
    thread = threading.Thread(target=node.run, daemon=True)
    thread.start()
    thread.join(timeout=2)
    assert not thread.is_alive()
    assert bus.is_closed and grabber.is_closed


def test_status_shows_the_calibrator_values():
    class StubCalibrator:
        is_calibrated, markers_found, reprojection_error_mm = True, 4, 0.4
        camera_height_mm = None
        plate_size_mm = (200.0, 200.0)
        marker_corners_mm = ()

        def update(self, frame):
            return True

        def calibrate(self, frame):  # the start-up calibration asks for it
            return self.reprojection_error_mm, 500.0
        def rectify(self, frame, size_px):  # the edit detector asks for it; this stub has no pixel -> board mapping
            raise NotCalibratedError("stub")

        def to_board_mm(self, u_px, v_px):  # BallTracker asks for it; a blob at one point is no ball
            return 0.0, 0.0

    node_bus = FakeBus()
    node = VisionNode(VisionVariables.load(), FakeGrabber(), node_bus, StubCalibrator())
    thread = threading.Thread(target=node.run, daemon=True)
    thread.start()
    time.sleep(STARTUP_WAIT_S + 0.3)
    node.stop()
    thread.join(timeout=2)
    latest = node_bus.messages(T.VISION_STATUS)[-1]
    assert latest["is_calibrated"] is True and latest["markers_found"] == 4
    assert latest["reprojection_error_mm"] == 0.4


class ReadMazeGrabber(FakeGrabber):
    """A clip during which read_maze arrives just before the frames with these indexes."""

    def __init__(self, frames: list[np.ndarray], read_maze_before_frames: tuple[int, ...]) -> None:
        super().__init__(clip_frames=frames, arrival_delay_s=ARRIVAL_DELAY_S)
        self.node: VisionNode | None = None
        self._read_maze_before_frames = read_maze_before_frames
        self._next_frame_index = 0

    def open_clip(self, clip_dir) -> bool:
        self._send_read_maze_if_due()
        return super().open_clip(clip_dir)

    def read(self):
        sample = super().read()
        self._next_frame_index += 1
        self._send_read_maze_if_due()  # the node runs the command before it reads the next frame
        return sample

    def _send_read_maze_if_due(self) -> None:
        if self._next_frame_index in self._read_maze_before_frames:
            self.node.on_command(with_envelope(T.CS_COMMAND, READ_MAZE_FIELDS, writer="cs_app"))


def play_clip(frames: list[np.ndarray], clip_dir, path_planner: PathPlanner | None = None,
              maze_scan_path: FakeScanPath | None = None, read_maze_before_frames: tuple[int, ...] = ()) -> FakeBus:
    """Run a VisionNode over these frames, as a clip, until the clip ends; the bus holds what it published."""
    bus = FakeBus()
    grabber = ReadMazeGrabber(frames, read_maze_before_frames)
    node = VisionNode(ball_variables(), grabber, bus, make_calibrator(), clip_dir=clip_dir, path_planner=path_planner,
                      maze_scan_path=maze_scan_path)
    grabber.node = node
    node.run()
    return bus


def test_ball_is_published_for_every_frame(tmp_path):
    config = load_vision_config()
    bus = play_clip([scene(config, (30.0, -20.0, BALL_DIAMETER_MM))] * 3, tmp_path)
    balls = bus.messages(T.VISION_BALL)
    assert [ball["seq"] for ball in balls] == [0, 1, 2]
    for ball in balls:  # also the first one: the markers and the ball are found in the same frame
        assert (ball["x_mm"], ball["y_mm"]) == pytest.approx((30.0, -20.0), abs=POSITION_TOLERANCE_MM)
        assert (ball["meas_x_mm"], ball["meas_y_mm"]) == pytest.approx((30.0, -20.0), abs=POSITION_TOLERANCE_MM)
        assert (ball["is_visible"], ball["is_predicted"], ball["is_on_exit"]) == (True, False, False)
        assert ARRIVAL_DELAY_S * 1000 <= ball["frame_age_ms"] < MAX_FRAME_AGE_MS


def test_ball_speed_comes_from_the_arrival_times_of_the_frames(tmp_path):
    """The fake camera gives a frame every 33 ms plus the time Vision needs, so the speed is a little under 90."""
    bus = play_clip(rolling_ball(load_vision_config()), tmp_path)
    latest = bus.messages(T.VISION_BALL)[-1]
    assert latest["vx_mm_s"] == pytest.approx(ROLLING_SPEED_MM_S, rel=0.5)
    assert latest["vy_mm_s"] == pytest.approx(0.0, abs=ROLLING_SPEED_MM_S / 10)


def test_ball_is_not_published_until_the_markers_have_been_seen_once(tmp_path):
    """IF-04. After that it is published for every frame, also when the markers are hidden for a long time."""
    with_markers = scene(load_vision_config())
    without_markers = np.full_like(with_markers, GREY)
    hidden_for_long = [without_markers] * (LAST_HOMOGRAPHY_HOLD_FRAMES + 2)
    bus = play_clip([without_markers, without_markers, with_markers] + hidden_for_long, tmp_path)
    assert len(bus.messages(T.VISION_BALL)) == 1 + len(hidden_for_long)


def test_route_answers_every_ball_message_while_a_maze_exists(tmp_path):
    """The example maze: from the cell north of the start the route goes east and then south to the exit."""
    frames = [scene(load_vision_config(), (*NORTH_OF_START_MM, BALL_DIAMETER_MM))] * 3
    bus = play_clip(frames, tmp_path, planner_with_example_maze())
    routes = bus.messages(T.PLAN_ROUTE)
    assert [route["ball_seq"] for route in routes] == [ball["seq"] for ball in bus.messages(T.VISION_BALL)] == [0, 1, 2]
    for route in routes:
        assert (route["maze_id"], route["status"]) == ("example-2x2", "valid")
        assert route["ball_cell"] == {"row": 1, "col": 0}
        assert route["target_points_mm"] == [[20.0, 20.0], [20.0, -20.0]]
        assert route["distance_to_exit_cells"] == 2


def test_route_is_invalid_while_the_ball_is_not_visible(tmp_path):
    bus = play_clip([scene(load_vision_config())] * 2, tmp_path, planner_with_example_maze())
    routes = bus.messages(T.PLAN_ROUTE)
    assert [route["ball_seq"] for route in routes] == [0, 1]
    for route in routes:
        assert (route["maze_id"], route["status"], route["ball_cell"]) == ("example-2x2", "invalid", None)
        assert (route["target_points_mm"], route["distance_to_exit_cells"]) == ([], None)


def run_camera(grabber: FakeGrabber, run_time_s: float, path_planner: PathPlanner | None = None) -> FakeBus:
    """Run a VisionNode on a camera for some time; the bus holds what it published."""
    bus = FakeBus()
    node = VisionNode(ball_variables(), grabber, bus, make_calibrator(), path_planner=path_planner)
    thread = threading.Thread(target=node.run, daemon=True)
    thread.start()
    time.sleep(run_time_s)
    assert thread.is_alive(), "the frame loop stopped by itself"
    node.stop()
    thread.join(timeout=2)
    return bus


def test_lost_camera_keeps_publishing_the_ball_as_not_visible():
    """C.8: a camera that gives 3 frames of a rolling ball and then nothing is lost after 1 s."""
    seen_frames = rolling_ball(load_vision_config())
    time_as_lost_s = 0.5
    run_time_s = len(seen_frames) * FRAME_PERIOD_S + CAMERA_LOST_TIMEOUT_S + time_as_lost_s
    bus = run_camera(FakeGrabber(clip_frames=seen_frames), run_time_s, planner_with_example_maze())
    balls, routes = bus.messages(T.VISION_BALL), bus.messages(T.PLAN_ROUTE)
    lost_balls = balls[len(seen_frames):]
    assert 0.6 * time_as_lost_s / FRAME_PERIOD_S < len(lost_balls) < 1.2 * time_as_lost_s / FRAME_PERIOD_S
    assert balls[len(seen_frames) - 1]["vx_mm_s"] > ROLLING_SPEED_MM_S / 2
    for ball in lost_balls:  # at rest, where it was seen last
        assert (ball["x_mm"], ball["y_mm"]) == pytest.approx(ROLLING_END_MM, abs=POSITION_TOLERANCE_MM)
        assert (ball["vx_mm_s"], ball["vy_mm_s"], ball["meas_x_mm"], ball["meas_y_mm"]) == (0.0, 0.0, None, None)
        assert (ball["is_visible"], ball["is_predicted"], ball["is_on_exit"]) == (False, False, False)
        assert ball["frame_age_ms"] == 0.0
    assert [route["ball_seq"] for route in routes] == [ball["seq"] for ball in balls]
    assert [route["status"] for route in routes[len(seen_frames):]] == ["invalid"] * len(lost_balls)


@pytest.mark.parametrize("frame_count", [0, 2])
def test_lost_camera_publishes_no_ball_before_the_markers_were_seen(frame_count):
    """Neither for a camera that never gave a frame, nor for one that only gave frames without the markers."""
    without_markers = np.full((480, 640, 3), GREY, dtype=np.uint8)
    bus = run_camera(FakeGrabber(clip_frames=[without_markers] * frame_count), CAMERA_LOST_TIMEOUT_S + 0.3)
    assert bus.messages(T.VISION_BALL) == []


def test_ball_is_visible_again_when_a_lost_camera_comes_back():
    seen_frames = [scene(load_vision_config(), (*NORTH_OF_START_MM, BALL_DIAMETER_MM))] * 3
    reads_without_a_frame = [None] * 35  # about 1.5 s: the camera is lost after 1 s
    bus = run_camera(FakeGrabber(clip_frames=seen_frames + reads_without_a_frame + seen_frames), run_time_s=2.3)
    balls = bus.messages(T.VISION_BALL)
    was_visible = [ball["is_visible"] for ball in balls]
    assert was_visible[:3] == [True] * 3 and was_visible[-3:] == [True] * 3
    assert False in was_visible[3:-3]
    assert [ball["seq"] for ball in balls] == list(range(len(balls)))
    assert (balls[-1]["x_mm"], balls[-1]["y_mm"]) == pytest.approx(NORTH_OF_START_MM, abs=POSITION_TOLERANCE_MM)


def test_no_route_is_published_without_a_maze(tmp_path):
    bus = play_clip([scene(load_vision_config(), (*NORTH_OF_START_MM, BALL_DIAMETER_MM))] * 2, tmp_path)
    assert len(bus.messages(T.VISION_BALL)) == 2
    assert bus.messages(T.PLAN_ROUTE) == []


# ------------------------------------------------------------ maze scan (#48)
def valid_outcome(maze, source: str = SOURCE_FILE_CHECKED) -> ScanOutcome:
    maze_match = maze.maze_id if source == SOURCE_FILE_CHECKED else NO_MAZE_MATCH
    return ScanOutcome(maze=maze, source=source, maze_match=maze_match, reason=None)


def failed_outcome(reason: str = "scan_differs") -> ScanOutcome:
    return ScanOutcome(maze=None, source=None, maze_match=NO_MAZE_MATCH, reason=reason)


def ball_frames(count: int) -> list[np.ndarray]:
    return [scene(load_vision_config(), (*NORTH_OF_START_MM, BALL_DIAMETER_MM))] * count


def test_a_valid_scan_publishes_the_maze_and_its_distance_map_with_the_same_maze_id(tmp_path):
    """The scan takes two frames; from the second one on every route is planned on the new maze."""
    scan_path = FakeScanPath(None, valid_outcome(example_maze()))
    bus = play_clip(ball_frames(4), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    mazes, maps = bus.messages(T.VISION_MAZE), bus.messages(T.PLAN_DISTANCE_MAP)
    assert [(maze["maze_id"], maze["source"]) for maze in mazes] == [("example-2x2", SOURCE_FILE_CHECKED)]
    assert mazes[0]["start_cell"] == {"row": 0, "col": 0} and mazes[0]["walls"] == [[14, 14], [9, 3]]
    assert [(m["maze_id"], m["rows"], m["cols"], m["steps"]) for m in maps] == [("example-2x2", 2, 2, EXAMPLE_STEPS)]
    assert [route["maze_id"] for route in bus.messages(T.PLAN_ROUTE)] == ["example-2x2"] * 3
    assert scan_path.start_count == 1 and scan_path.fed_frame_count == 2


def test_status_shows_the_maze_match_of_the_last_scan(tmp_path):
    scan_path = FakeScanPath(valid_outcome(example_maze()))
    bus = play_clip(ball_frames(STATUS_WAIT_FRAMES), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    assert bus.messages(T.VISION_STATUS)[-1]["maze_match"] == "example-2x2"


def test_a_changed_layout_gives_the_new_maze_id_on_both_topics_and_the_routes(tmp_path):
    changed = dataclasses.replace(example_maze(), maze_id="scan-20261204-140500")
    scan_path = FakeScanPath(valid_outcome(example_maze()), valid_outcome(changed, SOURCE_SCAN))
    bus = play_clip(ball_frames(4), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0, 2))
    new_id = changed.maze_id
    assert [maze["maze_id"] for maze in bus.messages(T.VISION_MAZE)] == ["example-2x2", new_id]
    assert [m["maze_id"] for m in bus.messages(T.PLAN_DISTANCE_MAP)] == ["example-2x2", new_id]
    assert [route["maze_id"] for route in bus.messages(T.PLAN_ROUTE)] == ["example-2x2"] * 2 + [new_id] * 2


def test_a_failed_scan_publishes_no_maze_and_stops_the_routes_of_the_old_maze(tmp_path):
    """C-R8: after a failed scan no route of the old maze_id is published."""
    scan_path = FakeScanPath(None, failed_outcome())
    bus = play_clip(ball_frames(4), tmp_path, planner_with_example_maze(), scan_path, read_maze_before_frames=(0,))
    assert bus.messages(T.VISION_MAZE) == [] and bus.messages(T.PLAN_DISTANCE_MAP) == []
    assert [route["ball_seq"] for route in bus.messages(T.PLAN_ROUTE)] == [0]
    assert len(bus.messages(T.VISION_BALL)) == 4


def test_a_maze_without_a_path_is_published_and_its_route_is_no_path(tmp_path):
    closed = dataclasses.replace(example_maze(), maze_id="closed-exit", walls=CLOSED_EXIT_WALLS)
    scan_path = FakeScanPath(valid_outcome(closed))
    bus = play_clip(ball_frames(2), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    assert [maze["maze_id"] for maze in bus.messages(T.VISION_MAZE)] == ["closed-exit"]
    assert [m["steps"] for m in bus.messages(T.PLAN_DISTANCE_MAP)] == [CLOSED_EXIT_STEPS]
    assert [route["status"] for route in bus.messages(T.PLAN_ROUTE)] == ["no_path"] * 2


def test_the_ball_diameter_of_a_new_maze_applies_from_the_frame_of_the_scan(tmp_path):
    """C.7: ball_diameter_mm applies from the next read_maze; a ball 3 times smaller is then no ball."""
    bigger_ball = dataclasses.replace(example_maze(), ball_diameter_mm=3 * BALL_DIAMETER_MM)
    scan_path = FakeScanPath(valid_outcome(bigger_ball))
    bus = play_clip(ball_frames(3), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(1,))
    assert [ball["meas_x_mm"] is not None for ball in bus.messages(T.VISION_BALL)] == [True, False, False]


# ------------------------------------------------------------ exit and wall hits (#51)
EXIT_MM = (20.0, -20.0)  # the exit marker of the example maze
WALL_HIT_FIELDS = {"kind": "wall_hit", "cell": {"row": 0, "col": 0}, "x_mm": -8.0, "y_mm": -20.0,
                   "wall_side": "e", "impact_speed_mm_s": 200.0}


def exit_frames(count: int) -> list[np.ndarray]:
    return [scene(load_vision_config(), (*EXIT_MM, BALL_DIAMETER_MM))] * count


def test_a_ball_on_the_exit_marker_is_on_exit_once_a_maze_exists(tmp_path):
    scan_path = FakeScanPath(valid_outcome(example_maze()))
    bus = play_clip(exit_frames(3), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    assert [ball["is_on_exit"] for ball in bus.messages(T.VISION_BALL)] == [True] * 3


def test_without_a_maze_the_ball_is_never_on_exit(tmp_path):
    bus = play_clip(exit_frames(2), tmp_path)
    assert [ball["is_on_exit"] for ball in bus.messages(T.VISION_BALL)] == [False] * 2
    assert bus.messages(T.VISION_EVENT) == []


def test_a_failed_scan_ends_is_on_exit(tmp_path):
    scan_path = FakeScanPath(valid_outcome(example_maze()), failed_outcome())
    bus = play_clip(exit_frames(3), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0, 1))
    assert [ball["is_on_exit"] for ball in bus.messages(T.VISION_BALL)] == [True, False, False]


class OneHitEventDetector:
    """Stands in for EventDetector: one wall hit for every ball sample."""

    def __init__(self, variables: VisionVariables) -> None:
        pass

    def update(self, state, maze) -> tuple[bool, list[dict]]:
        return False, [dict(WALL_HIT_FIELDS)]


def test_wall_hits_are_published_on_vision_event(tmp_path, monkeypatch):
    """Every event of EventDetector becomes one vision/event message (checked against its schema by FakeBus)."""
    monkeypatch.setattr("vision.vision_node.EventDetector", OneHitEventDetector)
    scan_path = FakeScanPath(valid_outcome(example_maze()))
    bus = play_clip(ball_frames(2), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    events = bus.messages(T.VISION_EVENT)
    assert len(events) == 2
    for event in events:
        assert {key: event[key] for key in WALL_HIT_FIELDS} == WALL_HIT_FIELDS


# ------------------------------------------------------------ vision/image (#52)
IMAGE_CLIP_FRAMES = 45  # 1.5 s of frames at 30 Hz


class FakeWindow:
    """Stands in for OverlayWindow: counts the images and the close."""

    def __init__(self) -> None:
        self.shown_shapes: list[tuple[int, ...]] = []
        self.is_closed = False

    def show(self, image: np.ndarray) -> None:
        self.shown_shapes.append(image.shape)

    def close(self) -> None:
        self.is_closed = True


def play_clip_with_overlay(tmp_path, image_rate_hz: int, window: FakeWindow | None = None,
                           frame_view=None) -> FakeBus:
    variables = ball_variables()
    variables.apply({"image_rate_hz": image_rate_hz})
    calibrator = make_calibrator()
    bus = FakeBus()
    grabber = FakeGrabber(clip_frames=ball_frames(IMAGE_CLIP_FRAMES))
    renderer = OverlayRenderer(calibrator, load_vision_config(), variables)
    node = VisionNode(variables, grabber, bus, calibrator, clip_dir=tmp_path, overlay_renderer=renderer,
                      overlay_window=window, frame_view=frame_view)
    node.run()
    return bus


def test_images_are_published_at_image_rate_hz(tmp_path):
    """10 images per second of the time the clip really took (a slow computer needs longer than 45 frames at 30 Hz),
    and not every frame has one."""
    started_s = time.monotonic()
    images = play_clip_with_overlay(tmp_path, image_rate_hz=10).messages(T.VISION_IMAGE)
    expected = (time.monotonic() - started_s) * 10
    assert expected * 0.6 <= len(images) <= expected * 1.2 + 1  # the first image comes with the first frame
    assert len(images) < IMAGE_CLIP_FRAMES
    decoded = cv2.imdecode(np.frombuffer(images[0], np.uint8), cv2.IMREAD_COLOR)
    assert decoded.shape[1] == IMAGE_WIDTH_PX


def test_image_rate_hz_zero_turns_the_images_off(tmp_path):
    assert play_clip_with_overlay(tmp_path, image_rate_hz=0).messages(T.VISION_IMAGE) == []


def test_the_image_of_a_frame_comes_after_its_ball_and_route(tmp_path):
    """The overlay must not delay vision/ball (C-R2): the first image follows the first ball message."""
    bus = play_clip_with_overlay(tmp_path, image_rate_hz=10)
    topics = [topic for topic, _ in bus.published]
    assert topics.index(T.VISION_BALL) < topics.index(T.VISION_IMAGE)


def test_the_window_shows_every_published_image_and_is_closed_at_the_end(tmp_path):
    window = FakeWindow()
    bus = play_clip_with_overlay(tmp_path, image_rate_hz=10, window=window)
    assert len(window.shown_shapes) == len(bus.messages(T.VISION_IMAGE)) > 0
    assert window.shown_shapes[0][1] == IMAGE_WIDTH_PX
    assert window.is_closed


def test_the_frame_view_gets_every_frame_with_its_overlay_while_the_image_rate_stays(tmp_path):
    """The demo view (python -m vision --side-by-side) draws every frame; vision/image keeps image_rate_hz."""
    viewed: list[tuple[tuple[int, ...], tuple[int, ...]]] = []
    frame_shape = ball_frames(1)[0].shape

    bus = play_clip_with_overlay(tmp_path, image_rate_hz=10,
                                 frame_view=lambda frame, overlay: viewed.append((frame.shape, overlay.shape)))

    assert len(viewed) == IMAGE_CLIP_FRAMES
    assert all(shape == frame_shape for shape, _ in viewed)
    assert all(overlay_shape[1] == IMAGE_WIDTH_PX for _, overlay_shape in viewed)
    assert 0 < len(bus.messages(T.VISION_IMAGE)) < IMAGE_CLIP_FRAMES


def test_the_frame_view_is_called_with_image_rate_hz_zero_too(tmp_path):
    viewed = []
    bus = play_clip_with_overlay(tmp_path, image_rate_hz=0, frame_view=lambda frame, overlay: viewed.append(1))
    assert len(viewed) == IMAGE_CLIP_FRAMES
    assert bus.messages(T.VISION_IMAGE) == []


# ------------------------------------------------------------ calibration at start-up (#117)
class CountingCalibrator:
    """Sees all 4 markers on every frame; calibrate() fails for the first `failures` calls."""

    is_calibrated, markers_found, reprojection_error_mm, camera_height_mm = True, 4, 0.3, None
    plate_size_mm = (200.0, 200.0)
    marker_corners_mm = ()

    def __init__(self, failures: int = 0) -> None:
        self.calibrate_calls = 0
        self._failures = failures

    def update(self, frame):
        return True

    def to_board_mm(self, u_px, v_px):
        return 0.0, 0.0

    def rectify(self, frame, size_px):  # the edit detector asks for it
        raise NotCalibratedError("stub")

    def calibrate(self, frame):
        self.calibrate_calls += 1
        if self.calibrate_calls <= self._failures:
            raise NotCalibratedError("test: not all markers seen")
        return 0.3, 500.0


def run_clip_with(calibrator, tmp_path, frame_count: int) -> None:
    node = VisionNode(ball_variables(), FakeGrabber(clip_frame_count=frame_count), FakeBus(), calibrator,
                      clip_dir=tmp_path)
    node.run()


def test_calibrate_runs_once_by_itself_at_start_up(tmp_path):
    calibrator = CountingCalibrator()
    run_clip_with(calibrator, tmp_path, frame_count=20)
    assert calibrator.calibrate_calls == 1


def test_a_failed_start_up_calibration_is_tried_again_on_a_later_frame(tmp_path, monkeypatch):
    monkeypatch.setattr("vision.vision_node.START_UP_CALIBRATION_RETRY_S", 0.1)  # 3 frames
    calibrator = CountingCalibrator(failures=2)
    run_clip_with(calibrator, tmp_path, frame_count=30)
    assert calibrator.calibrate_calls == 3  # two failures, then one success, then no more


def test_a_failing_start_up_calibration_does_not_try_on_every_frame(tmp_path):
    calibrator = CountingCalibrator(failures=1000)
    run_clip_with(calibrator, tmp_path, frame_count=20)  # about 0.7 s, shorter than the retry period
    assert calibrator.calibrate_calls == 1


def test_no_start_up_calibration_while_markers_are_missing(tmp_path):
    calibrator = CountingCalibrator()
    calibrator.markers_found = 3
    run_clip_with(calibrator, tmp_path, frame_count=10)
    assert calibrator.calibrate_calls == 0


def test_status_shows_a_reprojection_error_without_any_command(tmp_path):
    """A frame with the 4 markers: the first vision/status after it already has the error of the calibration."""
    config = load_vision_config()
    frame = cv2.cvtColor(draw_frame(config, board_to_pixel_matrix()), cv2.COLOR_GRAY2BGR)
    calibrator = BoardCalibrator(config)
    bus = FakeBus()
    node = VisionNode(ball_variables(), FakeGrabber(clip_frames=[frame] * 40), bus, calibrator, clip_dir=tmp_path)
    node.run()
    assert calibrator.camera_height_mm is not None
    assert bus.messages(T.VISION_STATUS)[-1]["reprojection_error_mm"] > 0.0


class CalibrateCameraGrabber(FakeGrabber):
    """A clip with the calibrator seeing 3 markers, then (after calibrate_camera arrived) all 4."""

    def __init__(self, calibrator: CountingCalibrator, command_before_frame: int, all_markers_from_frame: int) -> None:
        super().__init__(clip_frame_count=all_markers_from_frame + 10, arrival_delay_s=ARRIVAL_DELAY_S)
        self.node: VisionNode | None = None
        self._calibrator = calibrator
        self._command_before_frame = command_before_frame
        self._all_markers_from_frame = all_markers_from_frame
        self._next_frame_index = 0

    def read(self):
        if self._next_frame_index == self._command_before_frame:
            self.node.on_command(with_envelope(T.CS_COMMAND, CALIBRATE_CAMERA_FIELDS, writer="cs_app"))
        if self._next_frame_index == self._all_markers_from_frame:
            self._calibrator.markers_found = 4
        self._next_frame_index += 1
        return super().read()


def test_a_calibrate_camera_command_counts_as_the_calibration_at_start_up(tmp_path):
    """The command calibrates on the frame it finds; when the 4 markers show up later, start-up does not repeat it."""
    calibrator = CountingCalibrator()
    calibrator.markers_found = 3
    grabber = CalibrateCameraGrabber(calibrator, command_before_frame=3, all_markers_from_frame=8)
    node = VisionNode(ball_variables(), grabber, FakeBus(), calibrator, clip_dir=tmp_path)
    grabber.node = node
    node.run()
    assert calibrator.calibrate_calls == 1

def edit_states(bus: FakeBus) -> list[tuple]:
    return [(msg["state"], msg["reason"], msg["maze_id"]) for msg in bus.messages(T.VISION_EDIT_STATE)]


def test_edit_state_is_published_at_start_without_a_maze_and_without_a_game(running_node):
    _, bus = running_node(FakeGrabber())
    first = bus.messages(T.VISION_EDIT_STATE)[0]
    assert (first["state"], first["reason"], first["maze_id"], first["game_id"]) == \
        ("occluded", "markers_hidden", None, None)


def test_edit_state_carries_the_game_id_of_the_game_state(running_node):
    _, bus = running_node(FakeGrabber())
    bus.deliver(T.GAME_STATE, {**game_state_fields("paused"), "game_id": "20261204-140500"}, writer="game_manager")
    time.sleep(EDIT_STATE_REPEAT_S + 0.4)  # IF-04: the state is repeated every second
    assert bus.messages(T.VISION_EDIT_STATE)[-1]["game_id"] == "20261204-140500"


def test_read_maze_shows_rescanning_and_then_clear_with_the_maze_id(tmp_path):
    scan_path = FakeScanPath(None, valid_outcome(example_maze()))
    bus = play_clip(ball_frames(4), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    assert edit_states(bus) == [("occluded", "markers_hidden", None), ("rescanning", None, None),
                                ("clear", None, "example-2x2")]


def test_a_maze_without_a_path_is_clear_with_the_reason_no_path(tmp_path):
    closed = dataclasses.replace(example_maze(), maze_id="closed-exit", walls=CLOSED_EXIT_WALLS)
    bus = play_clip(ball_frames(2), tmp_path, maze_scan_path=FakeScanPath(valid_outcome(closed)),
                    read_maze_before_frames=(0,))
    assert edit_states(bus)[-1] == ("clear", "no_path", "closed-exit")


EXIT_CELL_CENTRE_MM = (20.0, -20.0)  # centre of the exit cell {row 0, col 1} of the example maze


def test_a_scanned_maze_with_a_closed_exit_is_clear_with_the_reason_no_path(tmp_path):
    """C-R8: a scanned maze has no start cell (IF-04); with the exit closed it must still give no_path."""
    closed = dataclasses.replace(example_maze(), maze_id="closed-exit", walls=CLOSED_EXIT_WALLS, start_cell=None)
    bus = play_clip(ball_frames(2), tmp_path, maze_scan_path=FakeScanPath(valid_outcome(closed)),
                    read_maze_before_frames=(0,))
    assert edit_states(bus)[-1] == ("clear", "no_path", "closed-exit")


def test_no_path_is_read_from_the_cell_where_the_ball_was_last_seen(tmp_path):
    """The ball sits in the exit cell, so it has a path even though no other cell reaches the exit.

    The scan ends on the second frame, so the ball of the first frame has been seen."""
    closed = dataclasses.replace(example_maze(), maze_id="closed-exit", walls=CLOSED_EXIT_WALLS, start_cell=None)
    frames = [scene(load_vision_config(), (*EXIT_CELL_CENTRE_MM, BALL_DIAMETER_MM))] * 3
    scan_path = FakeScanPath(None, valid_outcome(closed))
    bus = play_clip(frames, tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    assert edit_states(bus)[-1] == ("clear", None, "closed-exit")


@pytest.mark.parametrize("start_cell, ball_cell, steps, expected", [
    (None, None, CLOSED_EXIT_STEPS, False),  # scanned maze, exit closed: no cell but the exit reaches it
    (None, None, EXAMPLE_STEPS, True),
    ((0, 0), None, CLOSED_EXIT_STEPS, False),  # from the start cell of a maze file
    ((0, 0), None, EXAMPLE_STEPS, True),
    ((0, 0), (0, 1), CLOSED_EXIT_STEPS, True),  # the ball's cell comes first: the ball is in the exit cell
    (None, (1, 0), [[3, 0], [-1, 1]], False),  # the ball's cell cannot reach the exit, other cells can
    ((1, 0), (0, 0), [[3, 0], [-1, 1]], True),  # the start cell cannot, but the ball's cell can
    ((0, 0), None, None, True),  # no distance map: plan/route is invalid anyway
])
def test_has_path(start_cell, ball_cell, steps, expected):
    maze = dataclasses.replace(example_maze(), start_cell=start_cell)
    assert _has_path(maze, steps, ball_cell) is expected


class EditDuringPlayGrabber(ReadMazeGrabber):
    """Like ReadMazeGrabber; before the frames of stop_routes_before_frames the edit monitor reports a new edit, the
    way its thread does when the hand comes in (C.8)."""

    def __init__(self, frames, read_maze_before_frames, stop_routes_before_frames) -> None:
        super().__init__(frames, read_maze_before_frames)
        self._stop_routes_before_frames = stop_routes_before_frames

    def _send_read_maze_if_due(self) -> None:
        if self._next_frame_index in self._stop_routes_before_frames:
            self.node._edit_monitor._stop_routes()
        super()._send_read_maze_if_due()


def test_the_routes_stop_when_an_edit_starts_until_a_new_scan_is_valid(tmp_path):
    """C.8: "Hand in the playfield -> ... routes stop until a new scan is valid." Here the new scan finds the same
    maze (no wall moved), so the routes come back with the same maze_id."""
    scan_path = FakeScanPath(valid_outcome(example_maze()), None, valid_outcome(example_maze()))
    bus = FakeBus()
    grabber = EditDuringPlayGrabber(ball_frames(8), read_maze_before_frames=(0, 5), stop_routes_before_frames=(3,))
    node = VisionNode(ball_variables(), grabber, bus, make_calibrator(), clip_dir=tmp_path, maze_scan_path=scan_path)
    grabber.node = node
    node.run()
    routes = bus.messages(T.PLAN_ROUTE)
    assert [route["ball_seq"] for route in routes] == [0, 1, 2, 6, 7]
    assert {route["maze_id"] for route in routes} == {"example-2x2"}
    assert len(bus.messages(T.VISION_BALL)) == 8  # the ball goes on: only the routes stop


def test_a_failed_scan_is_published_as_not_clear_with_its_reason(tmp_path):
    scan_path = FakeScanPath(None, failed_outcome("exit_hidden"))
    bus = play_clip(ball_frames(4), tmp_path, maze_scan_path=scan_path, read_maze_before_frames=(0,))
    assert edit_states(bus)[-1] == ("occluded", "exit_hidden", None)


def test_read_maze_without_a_scan_path_does_not_change_the_edit_state(tmp_path):
    bus = play_clip(ball_frames(3), tmp_path, read_maze_before_frames=(0,))
    assert [state for state, _, _ in edit_states(bus)] == ["occluded"]


def test_the_edit_monitor_gets_a_rectified_160_by_120_copy_at_edit_rate_hz(tmp_path, monkeypatch):
    """The copy comes from BoardCalibrator.rectify; without a pixel -> board mapping it is None and markers_found 0."""
    submitted = []
    original_submit = EditMonitor.submit

    def spy(self, rectified, markers_found, ball_xy_mm, now):
        submitted.append((None if rectified is None else rectified.shape[:2], markers_found, ball_xy_mm, now))
        original_submit(self, rectified, markers_found, ball_xy_mm, now)

    monkeypatch.setattr(EditMonitor, "submit", spy)
    config = load_vision_config()
    without_markers = np.full_like(scene(config), GREY)
    play_clip([without_markers] + ball_frames(12), tmp_path)
    assert submitted[0][:3] == (None, 0, None)
    seen = [entry for entry in submitted if entry[0] is not None]
    assert seen and all(entry[:2] == ((120, 160), 4) for entry in seen)
    assert seen[0][2] == pytest.approx(NORTH_OF_START_MM, abs=POSITION_TOLERANCE_MM)
    period_s = 1.0 / VisionVariables.load().get("edit_rate_hz")
    assert all(later[3] - earlier[3] >= period_s - 1e-6 for earlier, later in zip(submitted, submitted[1:]))


def test_a_valid_scan_gives_the_maze_to_the_edit_monitor(tmp_path, monkeypatch):
    """Its exit and walls are then ignored by the edit detector (not taken for a hand)."""
    mazes = []
    monkeypatch.setattr(EditMonitor, "set_maze", lambda self, maze: mazes.append(maze))
    play_clip(ball_frames(4), tmp_path, maze_scan_path=FakeScanPath(None, valid_outcome(example_maze())),
              read_maze_before_frames=(0,))
    assert [maze.maze_id for maze in mazes] == ["example-2x2"]


def test_the_scan_requests_of_the_edit_monitor_reach_the_scan_path_in_the_frame_loop():
    """The monitor runs in its own thread, so it only queues: the scan starts and is cancelled by the frame loop."""
    scan_path = FakeScanPath()
    node = VisionNode(VisionVariables.load(), FakeGrabber(), FakeBus(), make_calibrator(), maze_scan_path=scan_path)
    node._edit_monitor._request_scan()
    node._edit_monitor._cancel_scan()
    assert (scan_path.start_count, scan_path.cancel_count) == (0, 0)  # nothing runs on the thread of the caller
    node._run_pending_commands()
    assert (scan_path.start_count, scan_path.cancel_count) == (1, 1)
