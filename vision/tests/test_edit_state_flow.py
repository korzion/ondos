"""Unit tests for EditStateFlow: the rules of vision/edit_state (section 5.5, IF-04)."""
from __future__ import annotations

import pytest

from shared import topics as T
from vision.edit_detector import EditObservation
from vision.edit_state_flow import REASON_NO_PATH, STATE_RESCANNING, EditStateFlow
from vision.maze_scan_path import SOURCE_SCAN, ScanOutcome
from vision.tests.maze_layouts import all_mazes

HAND = EditObservation("hand_present", "hand", False)
OCCLUDED = EditObservation("occluded", "markers_hidden", False)
CLEAR_SETTLING = EditObservation("clear", None, False)
CLEAR_DUE = EditObservation("clear", None, True)
MAZE = all_mazes()[0]
VALID = ScanOutcome(maze=MAZE, source=SOURCE_SCAN, maze_match="none", reason=None)


def failed(reason: str) -> ScanOutcome:
    return ScanOutcome(maze=None, source=None, maze_match="none", reason=reason)


class FakeClock:
    def __init__(self) -> None:
        self.now_s = 50.0

    def __call__(self) -> float:
        return self.now_s


@pytest.fixture
def clock() -> FakeClock:
    return FakeClock()


@pytest.fixture
def flow(clock) -> EditStateFlow:
    return EditStateFlow(clock)


def values(flow: EditStateFlow) -> tuple:
    return flow.state, flow.reason


def rescan_after_a_hand(flow: EditStateFlow) -> None:
    flow.update(HAND)
    flow.update(CLEAR_SETTLING)
    assert flow.update(CLEAR_DUE).start_scan


def test_the_values_are_the_ones_of_the_interface(flow):
    assert {"clear", "hand_present", "occluded", STATE_RESCANNING} <= set(T.EDIT_STATE_VALUES)
    assert REASON_NO_PATH in T.EDIT_REASON_VALUES


def test_before_anything_is_seen_the_state_is_occluded_and_not_clear(flow):
    assert values(flow) == ("occluded", "markers_hidden")
    assert flow.maze_id is None


def test_a_hand_and_an_occlusion_are_passed_on_with_their_reason(flow):
    flow.update(HAND)
    assert values(flow) == ("hand_present", "hand")
    flow.update(OCCLUDED)
    assert values(flow) == ("occluded", "markers_hidden")


def test_the_hand_leaving_does_not_make_it_clear(flow):
    flow.update(HAND)
    step = flow.update(CLEAR_SETTLING)
    assert values(flow) == ("hand_present", "hand")
    assert step.start_scan is False


def test_a_due_rescan_starts_a_scan_and_shows_rescanning(flow):
    flow.update(HAND)
    step = flow.update(CLEAR_DUE)
    assert step.start_scan is True
    assert values(flow) == (STATE_RESCANNING, None)


def test_the_scan_is_started_only_once(flow):
    rescan_after_a_hand(flow)
    assert flow.update(CLEAR_DUE).start_scan is False


def test_a_valid_scan_makes_it_clear_with_the_maze_id(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(VALID, has_path=True)
    assert values(flow) == ("clear", None)
    assert flow.maze_id == MAZE.maze_id
    assert flow.fields == {"state": "clear", "maze_id": MAZE.maze_id, "reason": None}


def test_a_valid_maze_without_a_path_is_clear_with_no_path(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(VALID, has_path=False)
    assert values(flow) == ("clear", REASON_NO_PATH)


@pytest.mark.parametrize("reason", ["scan_invalid", "scan_differs", "exit_hidden", "plate_not_level", "markers_hidden"])
def test_a_failed_scan_is_not_clear_and_shows_its_reason(flow, reason):
    rescan_after_a_hand(flow)
    flow.scan_finished(failed(reason), has_path=True)
    assert values(flow) == ("occluded", reason)
    assert flow.maze_id is None


def test_after_a_failed_scan_there_is_no_automatic_retry(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(failed("scan_invalid"), has_path=True)
    assert flow.update(CLEAR_DUE).start_scan is False
    assert flow.update(CLEAR_SETTLING).start_scan is False
    assert values(flow) == ("occluded", "scan_invalid")


def test_a_new_hand_after_a_failed_scan_opens_a_new_edit(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(failed("scan_invalid"), has_path=True)
    flow.update(HAND)
    assert values(flow) == ("hand_present", "hand")
    assert flow.update(CLEAR_DUE).start_scan is True


def test_a_hand_during_a_rescan_cancels_it(flow):
    rescan_after_a_hand(flow)
    step = flow.update(HAND)
    assert step.cancel_scan is True
    assert values(flow) == ("hand_present", "hand")
    flow.scan_finished(VALID, has_path=True)  # the late end of the cancelled scan is ignored
    assert values(flow) == ("hand_present", "hand")
    assert flow.maze_id is None


def test_an_occlusion_leaves_clear(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(VALID, has_path=True)
    flow.update(OCCLUDED)
    assert values(flow) == ("occluded", "markers_hidden")
    assert flow.maze_id == MAZE.maze_id  # the last valid maze stays known


def test_clear_stays_clear_while_nothing_happens(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(VALID, has_path=True)
    for _ in range(5):
        flow.update(CLEAR_SETTLING)
    assert values(flow) == ("clear", None)


def test_read_maze_scans_at_once_and_a_hand_does_not_cancel_it(flow):
    flow.update(HAND)
    assert flow.begin_manual_scan().start_scan is True
    assert values(flow) == (STATE_RESCANNING, None)
    step = flow.update(HAND)
    assert step.cancel_scan is False
    assert flow.state == STATE_RESCANNING
    flow.scan_finished(VALID, has_path=True)
    assert values(flow) == ("clear", None)


def test_read_maze_after_a_failed_scan_can_succeed(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(failed("scan_differs"), has_path=True)
    flow.begin_manual_scan()
    flow.scan_finished(VALID, has_path=True)
    assert values(flow) == ("clear", None)


def test_publish_on_the_first_check_on_every_change_and_every_second(flow, clock):
    assert flow.update(CLEAR_SETTLING).is_publish_due is True
    assert flow.update(CLEAR_SETTLING).is_publish_due is False
    assert flow.update(HAND).is_publish_due is True
    assert flow.update(HAND).is_publish_due is False
    clock.now_s += 0.99  # IF-04: on change + 1 Hz
    assert flow.tick().is_publish_due is False
    clock.now_s += 0.02
    assert flow.tick().is_publish_due is True
    assert flow.tick().is_publish_due is False


def test_a_new_maze_after_a_rescan_is_published_with_its_id(flow):
    rescan_after_a_hand(flow)
    flow.scan_finished(VALID, has_path=True)
    flow.update(HAND)
    flow.update(CLEAR_DUE)
    other = ScanOutcome(maze=MAZE.__class__(**{**MAZE.__dict__, "maze_id": "scan-other"}), source=SOURCE_SCAN,
                        maze_match="none", reason=None)
    assert flow.scan_finished(other, has_path=True).is_publish_due is True
    assert flow.maze_id == "scan-other"
