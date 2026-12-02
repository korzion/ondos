"""EditMonitor: detector and state flow behind one lock, with fakes for publishing and for the scan requests."""
from __future__ import annotations

import time

import pytest

from vision.edit_monitor import EDIT_FRAME_SIZE_PX, EditMonitor
from vision.edit_state_flow import EDIT_STATE_REPEAT_S
from vision.maze_scan_path import SOURCE_SCAN, ScanOutcome
from vision.tests.maze_layouts import all_mazes
from vision.tests.test_edit_detector import PLATE_SIZE_MM, FakeClock, maze_frame, with_hand
from vision.vision_config import MARKER_COUNT
from vision.vision_variables import VisionVariables

MAZE = all_mazes()[0]
VALID = ScanOutcome(maze=MAZE, source=SOURCE_SCAN, maze_match="none", reason=None)
FAILED = ScanOutcome(maze=None, source=None, maze_match="none", reason="scan_differs")
THREAD_WAIT_S = 3.0


class Recorder:
    def __init__(self) -> None:
        self.published: list[dict] = []
        self.scan_requests = 0
        self.cancels = 0
        self.route_stops = 0

    def publish(self, fields: dict) -> None:
        self.published.append(dict(fields))

    def request_scan(self) -> None:
        self.scan_requests += 1

    def cancel_scan(self) -> None:
        self.cancels += 1

    def stop_routes(self) -> None:
        self.route_stops += 1

    @property
    def states(self) -> list[tuple]:
        return [(fields["state"], fields["reason"]) for fields in self.published]


@pytest.fixture
def clock() -> FakeClock:
    return FakeClock()


@pytest.fixture
def variables() -> VisionVariables:
    return VisionVariables.load()


@pytest.fixture
def recorder() -> Recorder:
    return Recorder()


@pytest.fixture
def monitor(variables, clock, recorder) -> EditMonitor:
    return EditMonitor(variables, PLATE_SIZE_MM, recorder.publish, recorder.request_scan, recorder.cancel_scan,
                       recorder.stop_routes, clock)


def check(monitor: EditMonitor, clock: FakeClock, frame, times: int = 1, markers_found: int = MARKER_COUNT) -> None:
    """One frame handed over and one round of the thread, as the frame loop and the thread would do it."""
    for _ in range(times):
        monitor.submit(frame, markers_found, None, clock.now_s)
        monitor.process_pending()


def wait_for_the_clear_time(clock: FakeClock, variables: VisionVariables) -> None:
    clock.now_s += variables.get("edit_clear_time_s") * 2


def rescan_after_a_hand(monitor, clock, variables) -> None:
    check(monitor, clock, maze_frame(), times=5)
    check(monitor, clock, with_hand(maze_frame()), times=3)
    check(monitor, clock, maze_frame(), times=3)
    wait_for_the_clear_time(clock, variables)
    check(monitor, clock, maze_frame())


def test_the_first_state_is_published_at_start(monitor, recorder):
    monitor.start()
    monitor.stop()
    assert recorder.published[0] == {"state": "occluded", "maze_id": None, "reason": "markers_hidden"}


def test_the_detector_runs_at_edit_rate_hz(monitor, variables):
    period_s = 1.0 / variables.get("edit_rate_hz")
    assert monitor.is_frame_due(100.0) is True
    monitor.submit(maze_frame(), MARKER_COUNT, None, 100.0)
    assert monitor.is_frame_due(100.0 + period_s * 0.9) is False
    assert monitor.is_frame_due(100.0 + period_s + 0.001) is True


def test_a_hand_is_published_and_a_rescan_is_requested_once_the_playfield_is_still(monitor, clock, variables, recorder):
    rescan_after_a_hand(monitor, clock, variables)
    assert recorder.states[-2:] == [("hand_present", "hand"), ("rescanning", None)]
    assert recorder.scan_requests == 1
    check(monitor, clock, maze_frame(), times=5)
    assert recorder.scan_requests == 1


def test_a_valid_scan_makes_it_clear_with_the_maze_id(monitor, clock, variables, recorder):
    rescan_after_a_hand(monitor, clock, variables)
    monitor.scan_finished(VALID, has_path=True)
    assert recorder.published[-1] == {"state": "clear", "maze_id": MAZE.maze_id, "reason": None}


def test_after_a_valid_scan_the_playfield_is_not_scanned_again_until_the_next_edit(monitor, clock, variables, recorder):
    rescan_after_a_hand(monitor, clock, variables)
    monitor.scan_finished(VALID, has_path=True)
    wait_for_the_clear_time(clock, variables)
    check(monitor, clock, maze_frame(), times=5)
    assert (recorder.scan_requests, recorder.states[-1]) == (1, ("clear", None))


def test_a_failed_scan_is_not_clear_and_is_not_tried_again(monitor, clock, variables, recorder):
    rescan_after_a_hand(monitor, clock, variables)
    monitor.scan_finished(FAILED, has_path=True)
    assert recorder.states[-1] == ("occluded", "scan_differs")
    wait_for_the_clear_time(clock, variables)
    check(monitor, clock, maze_frame(), times=5)
    assert (recorder.scan_requests, recorder.states[-1]) == (1, ("occluded", "scan_differs"))


def test_a_hand_during_the_scan_cancels_it_and_a_new_rescan_follows(monitor, clock, variables, recorder):
    rescan_after_a_hand(monitor, clock, variables)
    check(monitor, clock, with_hand(maze_frame()), times=3)
    assert (recorder.cancels, recorder.states[-1]) == (1, ("hand_present", "hand"))
    monitor.scan_finished(VALID, has_path=True)  # the late end of the cancelled scan
    assert recorder.states[-1] == ("hand_present", "hand")
    check(monitor, clock, maze_frame(), times=3)
    wait_for_the_clear_time(clock, variables)
    check(monitor, clock, maze_frame())
    assert recorder.scan_requests == 2


def test_read_maze_shows_rescanning_without_a_scan_request_of_the_flow(monitor, recorder):
    monitor.begin_manual_scan()
    assert recorder.states == [("rescanning", None)]
    assert recorder.scan_requests == 0
    monitor.scan_finished(VALID, has_path=False)
    assert recorder.published[-1] == {"state": "clear", "maze_id": MAZE.maze_id, "reason": "no_path"}


def test_the_state_is_repeated_every_second_also_without_frames(monitor, clock, recorder):
    monitor.process_pending()
    count = len(recorder.published)
    clock.now_s += EDIT_STATE_REPEAT_S - 0.01
    monitor.process_pending()
    assert len(recorder.published) == count
    clock.now_s += 0.02
    monitor.process_pending()
    assert len(recorder.published) == count + 1


def test_without_edit_detection_there_is_no_rescan(monitor, clock, variables, recorder):
    variables.apply({"edit_detection_enabled": False})
    check(monitor, clock, maze_frame(), times=5)
    wait_for_the_clear_time(clock, variables)
    check(monitor, clock, maze_frame(), times=5)
    assert recorder.scan_requests == 0
    assert recorder.states[-1] == ("occluded", "markers_hidden")


def test_without_markers_the_frame_is_not_used_and_the_state_is_occluded(monitor, clock, variables, recorder):
    check(monitor, clock, maze_frame(), times=5)
    check(monitor, clock, None, times=variables.get("occluded_frames") + 1, markers_found=0)
    assert recorder.states[-1] == ("occluded", "markers_hidden")


def test_the_thread_publishes_a_hand_and_stops(variables, recorder):
    monitor = EditMonitor(variables, PLATE_SIZE_MM, recorder.publish, recorder.request_scan, recorder.cancel_scan,
                          recorder.stop_routes)
    monitor.start()
    try:
        for _ in range(variables.get("edit_enter_frames") + 4):
            monitor.submit(maze_frame(), MARKER_COUNT, None, time.monotonic())
            time.sleep(0.03)
        monitor.submit(with_hand(maze_frame()), MARKER_COUNT, None, time.monotonic())
        deadline = time.monotonic() + THREAD_WAIT_S
        while ("hand_present", "hand") not in recorder.states and time.monotonic() < deadline:
            for _ in range(3):
                monitor.submit(with_hand(maze_frame()), MARKER_COUNT, None, time.monotonic())
                time.sleep(0.03)
    finally:
        monitor.stop()
    assert ("hand_present", "hand") in recorder.states
    assert monitor._thread is not None and not monitor._thread.is_alive()


def test_an_error_in_one_round_does_not_end_the_thread(variables, recorder):
    calls = []

    def publish(fields: dict) -> None:
        calls.append(fields)
        if len(calls) == 2:
            raise RuntimeError("the bus is gone for a moment")

    monitor = EditMonitor(variables, PLATE_SIZE_MM, publish, recorder.request_scan, recorder.cancel_scan,
                          recorder.stop_routes)
    monitor.start()  # first publish
    try:
        monitor.submit(with_hand(maze_frame()), MARKER_COUNT, None, time.monotonic())
        for _ in range(variables.get("edit_enter_frames") + 6):  # the second publish fails inside the thread
            monitor.submit(with_hand(maze_frame()), MARKER_COUNT, None, time.monotonic())
            time.sleep(0.03)
        monitor.submit(maze_frame(), MARKER_COUNT, None, time.monotonic())
        deadline = time.monotonic() + THREAD_WAIT_S
        while len(calls) < 3 and time.monotonic() < deadline:
            time.sleep(0.05)
    finally:
        monitor.stop()
    assert len(calls) >= 3


def test_the_exit_of_the_last_valid_maze_is_not_taken_for_a_hand(monitor, clock, recorder):
    from dataclasses import replace
    from vision.tests.test_edit_detector import EXAMPLE_MAZE, with_blob
    maze = replace(EXAMPLE_MAZE, exit_x_mm=20.0, exit_y_mm=-20.0, exit_radius_mm=20.0)
    monitor.set_maze(maze)
    check(monitor, clock, maze_frame(), times=3)
    check(monitor, clock, with_blob(maze_frame(), (maze.exit_x_mm, maze.exit_y_mm), 7), times=5)
    assert all(state != "hand_present" for state, _ in recorder.states)


def test_the_copy_size_is_the_one_of_the_design():
    assert EDIT_FRAME_SIZE_PX == (160, 120)


def test_a_hand_after_a_valid_scan_stops_the_routes_once(monitor, clock, variables, recorder):
    """C.8: the routes stop when the edit starts, once for the edit, not for every check that sees the hand."""
    rescan_after_a_hand(monitor, clock, variables)
    monitor.scan_finished(VALID, has_path=True)
    before = recorder.route_stops
    check(monitor, clock, maze_frame(), times=3)
    assert recorder.route_stops == before  # clear: the routes go on
    check(monitor, clock, with_hand(maze_frame()), times=variables.get("edit_enter_frames") + 3)
    assert recorder.states[-1] == ("hand_present", "hand")
    assert recorder.route_stops == before + 1
