"""Unit tests for EditDetector on synthetic rectified frames (160 x 120): black floor, white walls, a grey 'hand'."""
from __future__ import annotations

import cv2
import numpy as np
import pytest

from dataclasses import replace
from pathlib import Path

from shared import topics as T
from shared.mazes import MazeGrid
from vision.edit_detector import (
    HAND_EXIT_CHECKS,
    REASON_HAND,
    REASON_MARKERS_HIDDEN,
    STATE_CLEAR,
    STATE_HAND_PRESENT,
    STATE_OCCLUDED,
    EditDetector,
)
from vision.vision_config import MARKER_COUNT
from vision.vision_variables import VisionVariables

WIDTH_PX = 160
HEIGHT_PX = 120
PLATE_SIZE_MM = (200.0, 200.0)
FLOOR_LEVEL = 30
WALL_LEVEL = 240
HAND_LEVEL = 190  # skin: the hand of the demo video (median 185) and the hand_bgr of C-T8
DIM_HAND_LEVEL = 150  # a hand in shade, still above the floor level
HAND_SIZE_PX = (40, 30)  # about 2500 mm2 on this playfield, far above the 340 mm2 starting value
NOISE_SIGMA = 2.0


class FakeClock:
    def __init__(self) -> None:
        self.now_s = 100.0

    def __call__(self) -> float:
        return self.now_s


def maze_frame(wall_offset_px: int = 0) -> np.ndarray:
    """Black floor with a few white wall lines (2 px wide); wall_offset_px moves one of them."""
    frame = np.full((HEIGHT_PX, WIDTH_PX), FLOOR_LEVEL, dtype=np.uint8)
    frame[:, 20:22] = WALL_LEVEL
    frame[40:42, :] = WALL_LEVEL
    frame[80 + wall_offset_px:82 + wall_offset_px, 30:100] = WALL_LEVEL
    return frame


def with_hand(frame: np.ndarray, left_px: int = 60, top_px: int = 40, level: int = HAND_LEVEL) -> np.ndarray:
    result = frame.copy()
    result[top_px:top_px + HAND_SIZE_PX[1], left_px:left_px + HAND_SIZE_PX[0]] = level
    return result


@pytest.fixture
def variables() -> VisionVariables:
    return VisionVariables.load()


@pytest.fixture
def clock() -> FakeClock:
    return FakeClock()


@pytest.fixture
def detector(variables, clock) -> EditDetector:
    return EditDetector(variables, PLATE_SIZE_MM, clock)


def feed(detector: EditDetector, frame: np.ndarray, times: int = 1, markers_found: int = MARKER_COUNT):
    observation = None
    for _ in range(times):
        observation = detector.update(frame, markers_found)
    return observation


def test_the_states_and_reasons_are_the_ones_of_the_interface():
    assert {STATE_CLEAR, STATE_HAND_PRESENT, STATE_OCCLUDED} <= set(T.EDIT_STATE_VALUES)
    assert {REASON_HAND, REASON_MARKERS_HIDDEN} <= set(T.EDIT_REASON_VALUES)


def test_a_still_empty_playfield_is_clear(detector):
    observation = feed(detector, maze_frame(), times=10)
    assert (observation.state, observation.reason, observation.is_rescan_due) == (STATE_CLEAR, None, False)


def test_a_hand_needs_edit_enter_frames_checks_in_a_row(detector, variables):
    feed(detector, maze_frame())
    enter_frames = variables.get("edit_enter_frames")
    for _ in range(enter_frames - 1):
        assert detector.update(with_hand(maze_frame()), MARKER_COUNT).state == STATE_CLEAR
    observation = detector.update(with_hand(maze_frame()), MARKER_COUNT)
    assert (observation.state, observation.reason) == (STATE_HAND_PRESENT, REASON_HAND)


def test_a_hand_resting_without_moving_stays_hand_present(detector):
    feed(detector, maze_frame())
    observation = feed(detector, with_hand(maze_frame()), times=30)
    assert observation.state == STATE_HAND_PRESENT


def test_a_ball_sized_blob_is_not_a_hand(detector):
    frame = maze_frame()
    frame[50:60, 70:80] = HAND_LEVEL  # 10 x 10 px = about 200 mm2, below edit_min_area_mm2
    feed(detector, maze_frame())
    assert feed(detector, frame, times=10).state == STATE_CLEAR


def test_a_moved_wall_alone_is_not_a_hand(detector):
    feed(detector, maze_frame())
    assert feed(detector, maze_frame(wall_offset_px=12), times=5).state == STATE_CLEAR


def test_camera_noise_is_not_a_hand(detector):
    rng = np.random.default_rng(1)
    for _ in range(20):
        noisy = np.clip(maze_frame() + rng.normal(0, NOISE_SIGMA, (HEIGHT_PX, WIDTH_PX)), 0, 255).astype(np.uint8)
        assert detector.update(noisy, MARKER_COUNT).state == STATE_CLEAR


def test_hand_ends_after_it_leaves(detector):
    feed(detector, maze_frame())
    feed(detector, with_hand(maze_frame()), times=5)
    assert feed(detector, maze_frame(), times=HAND_EXIT_CHECKS + 1).state == STATE_CLEAR


def test_before_the_first_frame_the_state_is_occluded_with_markers_hidden(detector):
    assert (detector.observation.state, detector.observation.reason) == (STATE_OCCLUDED, REASON_MARKERS_HIDDEN)


def test_start_up_counts_as_an_edit_so_a_first_rescan_is_due(detector, variables, clock):
    """IF-04: clear only after a valid rescan, also after a restart."""
    feed(detector, maze_frame())
    assert feed(detector, maze_frame(), times=5).is_rescan_due is False  # not still long enough yet
    clock.now_s += variables.get("edit_clear_time_s") * 2
    assert feed(detector, maze_frame()).is_rescan_due is True
    detector.mark_scanned()
    clock.now_s += 10
    assert feed(detector, maze_frame()).is_rescan_due is False  # no hand since: nothing more to rescan


def test_rescan_is_due_after_a_hand_and_edit_clear_time_s_of_stillness(detector, variables, clock):
    feed(detector, maze_frame())
    detector.mark_scanned()  # the start-up rescan is done
    feed(detector, with_hand(maze_frame()), times=5)
    changed = maze_frame(wall_offset_px=12)
    feed(detector, changed, times=HAND_EXIT_CHECKS + 1)
    clear_time_s = variables.get("edit_clear_time_s")
    clock.now_s += clear_time_s * 0.5
    assert feed(detector, changed).is_rescan_due is False
    clock.now_s += clear_time_s
    assert feed(detector, changed).is_rescan_due is True


def test_movement_restarts_the_stillness_timer(detector, variables, clock):
    feed(detector, maze_frame())
    detector.mark_scanned()
    feed(detector, with_hand(maze_frame()), times=5)
    feed(detector, maze_frame(), times=HAND_EXIT_CHECKS + 1)
    clock.now_s += variables.get("edit_clear_time_s") * 0.8
    feed(detector, maze_frame(wall_offset_px=12))  # something moves again
    feed(detector, maze_frame(wall_offset_px=12))
    clock.now_s += variables.get("edit_clear_time_s") * 0.8
    assert feed(detector, maze_frame(wall_offset_px=12)).is_rescan_due is False


def test_mark_scanned_ends_the_rescan_request(detector, variables, clock):
    feed(detector, maze_frame())
    detector.mark_scanned()
    feed(detector, with_hand(maze_frame()), times=5)
    feed(detector, maze_frame(), times=HAND_EXIT_CHECKS + 1)
    clock.now_s += variables.get("edit_clear_time_s") * 2
    assert feed(detector, maze_frame()).is_rescan_due is True
    detector.mark_scanned()
    assert feed(detector, maze_frame()).is_rescan_due is False


def test_hidden_markers_give_occluded_after_occluded_frames(detector, variables):
    feed(detector, maze_frame())
    limit = variables.get("occluded_frames")
    for _ in range(limit - 1):
        assert detector.update(maze_frame(), MARKER_COUNT - 1).state == STATE_CLEAR
    observation = detector.update(maze_frame(), MARKER_COUNT - 1)
    assert (observation.state, observation.reason) == (STATE_OCCLUDED, REASON_MARKERS_HIDDEN)


def test_clear_again_when_the_markers_return(detector, variables):
    feed(detector, maze_frame())
    feed(detector, maze_frame(), times=variables.get("occluded_frames"), markers_found=MARKER_COUNT - 1)
    assert feed(detector, maze_frame(), times=3).state == STATE_CLEAR


def test_an_occlusion_is_an_edit_so_a_rescan_is_due_after_it(detector, variables, clock):
    feed(detector, maze_frame())
    detector.mark_scanned()
    feed(detector, maze_frame(), times=variables.get("occluded_frames"), markers_found=MARKER_COUNT - 1)
    feed(detector, maze_frame(), times=3)
    clock.now_s += variables.get("edit_clear_time_s") * 2
    assert feed(detector, maze_frame()).is_rescan_due is True


def test_a_hand_is_kept_while_markers_are_briefly_missing(detector):
    feed(detector, maze_frame())
    feed(detector, with_hand(maze_frame()), times=5)
    assert detector.update(with_hand(maze_frame()), MARKER_COUNT - 1).state == STATE_HAND_PRESENT


def test_detection_switched_off_is_always_clear(detector, variables):
    variables.apply({"edit_detection_enabled": False})
    feed(detector, maze_frame())
    observation = feed(detector, with_hand(maze_frame()), times=10)
    assert (observation.state, observation.is_rescan_due) == (STATE_CLEAR, False)


def test_edit_min_area_mm2_is_live(detector, variables):
    variables.apply({"edit_min_area_mm2": 5000.0})
    feed(detector, maze_frame())
    assert feed(detector, with_hand(maze_frame()), times=10).state == STATE_CLEAR


def test_colour_frames_are_accepted(detector):
    feed(detector, cv2.cvtColor(maze_frame(), cv2.COLOR_GRAY2BGR))
    observation = feed(detector, cv2.cvtColor(with_hand(maze_frame()), cv2.COLOR_GRAY2BGR), times=5)
    assert observation.state == STATE_HAND_PRESENT


EXAMPLE_MAZE = MazeGrid.load(str(Path(__file__).resolve().parents[2] / "shared" / "interfaces" / "examples" / "maze_file.json"))
PX_PER_MM = (WIDTH_PX / PLATE_SIZE_MM[0], HEIGHT_PX / PLATE_SIZE_MM[1])


def pixel_of(x_mm: float, y_mm: float) -> tuple[int, int]:
    """(column, row) of a board point in the rectified layout: column 0 = -x edge, row 0 = +y edge."""
    return (round((x_mm + PLATE_SIZE_MM[0] / 2) * PX_PER_MM[0]), round((PLATE_SIZE_MM[1] / 2 - y_mm) * PX_PER_MM[1]))


def with_blob(frame: np.ndarray, centre_mm: tuple[float, float], half_size_px: int) -> np.ndarray:
    result = frame.copy()
    column, row = pixel_of(*centre_mm)
    result[row - half_size_px:row + half_size_px, column - half_size_px:column + half_size_px] = HAND_LEVEL
    return result


def test_a_blob_on_the_ball_is_ignored_when_the_ball_position_is_given(detector):
    blob = with_blob(maze_frame(), (0.0, 0.0), 7)  # 14 x 14 px = about 410 mm2: a hand without the ball mask
    feed(detector, maze_frame())
    assert feed(detector, blob, times=5).state == STATE_HAND_PRESENT
    other = EditDetector(VisionVariables.load(), PLATE_SIZE_MM, FakeClock())
    feed(other, maze_frame())
    for _ in range(5):
        observation = other.update(blob, MARKER_COUNT, ball_xy_mm=(0.0, 0.0))
    assert observation.state == STATE_CLEAR


def test_without_a_maze_the_ball_mask_uses_the_ball_diameter_mm_variable(variables):
    blob = with_blob(maze_frame(), (0.0, 0.0), 20)  # 40 x 40 px = about 3300 mm2: only a very wide ball circle covers it
    results = {}
    for diameter_mm in (12.0, 40.0):
        variables.apply({"ball_diameter_mm": diameter_mm})
        detector = EditDetector(variables, PLATE_SIZE_MM, FakeClock())
        feed(detector, maze_frame())
        for _ in range(5):
            observation = detector.update(blob, MARKER_COUNT, ball_xy_mm=(0.0, 0.0))
        results[diameter_mm] = observation.state
    assert results == {12.0: STATE_HAND_PRESENT, 40.0: STATE_CLEAR}


def test_a_bright_exit_marker_is_ignored_after_set_maze(detector):
    maze = replace(EXAMPLE_MAZE, exit_x_mm=20.0, exit_y_mm=-20.0, exit_radius_mm=20.0)
    blob = with_blob(maze_frame(), (maze.exit_x_mm, maze.exit_y_mm), 7)
    feed(detector, maze_frame())
    assert feed(detector, blob, times=5).state == STATE_HAND_PRESENT
    other = EditDetector(VisionVariables.load(), PLATE_SIZE_MM, FakeClock())
    other.set_maze(maze)
    feed(other, maze_frame())
    assert feed(other, blob, times=5).state == STATE_CLEAR


def test_a_thick_bright_wall_area_is_ignored_after_set_maze(detector):
    """The south wall of cell (0, 0) lies at y = origin_y between x = origin_x and origin_x + cell size."""
    maze = replace(EXAMPLE_MAZE, wall_thickness_mm=12.0)
    centre_mm = (maze.origin_x_mm + maze.cell_size_mm / 2, maze.origin_y_mm)
    bar = maze_frame()
    column, row = pixel_of(*centre_mm)
    bar[row - 4:row + 4, column - 14:column + 14] = HAND_LEVEL  # 8 px tall: survives the opening, a hand-sized blob
    feed(detector, maze_frame())
    assert feed(detector, bar, times=5).state == STATE_HAND_PRESENT
    other = EditDetector(VisionVariables.load(), PLATE_SIZE_MM, FakeClock())
    other.set_maze(maze)
    feed(other, maze_frame())
    assert feed(other, bar, times=5).state == STATE_CLEAR


def test_a_hand_away_from_the_walls_is_still_seen_after_set_maze(detector):
    detector.set_maze(EXAMPLE_MAZE)
    feed(detector, maze_frame())
    assert feed(detector, with_hand(maze_frame()), times=5).state == STATE_HAND_PRESENT


def test_tilting_the_plate_alone_is_never_a_hand(detector):
    """The plate tilts: the wall tops shift in the rectified image by up to wall_height * tan(max_tilt_deg)."""
    maze = replace(EXAMPLE_MAZE, wall_thickness_mm=12.0)
    detector.set_maze(maze)
    centre_mm = (maze.origin_x_mm + maze.cell_size_mm / 2, maze.origin_y_mm)
    column, row = pixel_of(*centre_mm)

    def wall_top(shift_px: int) -> np.ndarray:
        frame = maze_frame()
        frame[row - 4 + shift_px:row + 4 + shift_px, column - 14:column + 14] = HAND_LEVEL  # a thick bright wall top
        return frame

    feed(detector, wall_top(0))
    for shift_px in (1, 1, 0, -1, 0, 1, 0):
        assert detector.update(wall_top(shift_px), MARKER_COUNT).state == STATE_CLEAR


def test_before_the_first_scan_there_is_no_wall_mask(detector):
    feed(detector, maze_frame())
    assert feed(detector, with_blob(maze_frame(), (0.0, 0.0), 7), times=5).state == STATE_HAND_PRESENT


# ------------------------------------------------------------ the printed plate (demo video, 2026-12-04)
DARK_GREY_FLOOR_LEVEL = 90  # the printed plate's floor under side light
MARKER_CENTRE_MM = (80.0, -80.0)
MARKER_SIDE_MM = 18.0
MARKER_BORDER_MM = 2.5  # the white border of the printed marker


def marker_corners_mm(centre_mm: tuple[float, float], side_mm: float) -> np.ndarray:
    half_mm = side_mm / 2
    return np.array([[centre_mm[0] + dx * half_mm, centre_mm[1] + dy * half_mm]
                     for dx, dy in ((-1, 1), (1, 1), (1, -1), (-1, -1))])


def with_bright_marker(frame: np.ndarray) -> np.ndarray:
    """The marker with its white border, shining like a hand (all of it bright)."""
    result = frame.copy()
    corners = marker_corners_mm(MARKER_CENTRE_MM, MARKER_SIDE_MM + 2 * MARKER_BORDER_MM)
    left, top = pixel_of(corners[:, 0].min(), corners[:, 1].max())
    right, bottom = pixel_of(corners[:, 0].max(), corners[:, 1].min())
    result[top:bottom, left:right] = HAND_LEVEL
    return result


def test_a_dark_grey_floor_is_no_hand(detector):
    floor = maze_frame()
    floor[floor == FLOOR_LEVEL] = DARK_GREY_FLOOR_LEVEL
    assert feed(detector, floor, times=5).state == STATE_CLEAR


def test_a_shining_marker_square_is_ignored_when_the_marker_corners_are_given(detector):
    bright = with_bright_marker(maze_frame())
    feed(detector, maze_frame())
    assert feed(detector, bright, times=5).state == STATE_HAND_PRESENT
    other = EditDetector(VisionVariables.load(), PLATE_SIZE_MM, FakeClock(),
                         [marker_corners_mm(MARKER_CENTRE_MM, MARKER_SIDE_MM)])
    feed(other, maze_frame())
    assert feed(other, bright, times=5).state == STATE_CLEAR


def test_a_hand_next_to_an_ignored_marker_is_still_seen():
    detector = EditDetector(VisionVariables.load(), PLATE_SIZE_MM, FakeClock(),
                            [marker_corners_mm(MARKER_CENTRE_MM, MARKER_SIDE_MM)])
    feed(detector, maze_frame())
    assert feed(detector, with_hand(maze_frame()), times=5).state == STATE_HAND_PRESENT


def test_a_hand_seen_before_the_first_maze_is_dropped_by_set_maze(detector):
    """Before the first scan the walls of the printed plate look like a hand; read_maze must not end in hand_present."""
    feed(detector, maze_frame())
    assert feed(detector, with_hand(maze_frame()), times=5).state == STATE_HAND_PRESENT
    detector.set_maze(EXAMPLE_MAZE)
    assert detector.observation.state == STATE_CLEAR


def test_no_rescan_is_due_for_an_edit_seen_before_a_valid_scan(detector, variables, clock):
    feed(detector, maze_frame())
    feed(detector, with_hand(maze_frame()), times=5)
    feed(detector, maze_frame(), times=HAND_EXIT_CHECKS + 1)
    detector.set_maze(EXAMPLE_MAZE)
    clock.now_s += variables.get("edit_clear_time_s") * 2
    assert feed(detector, maze_frame()).is_rescan_due is False


def test_a_hand_in_shade_is_still_seen(detector):
    """A later raise of the floor level must not lose a shaded hand."""
    feed(detector, maze_frame())
    assert feed(detector, with_hand(maze_frame(), level=DIM_HAND_LEVEL), times=5).state == STATE_HAND_PRESENT


def test_an_edit_during_a_read_maze_scan_still_asks_for_a_rescan(detector, variables, clock):
    """A hand during a manual scan is ignored by the flow; the pending edit triggers the rescan after it."""
    feed(detector, maze_frame())
    detector.set_maze(EXAMPLE_MAZE)
    detector.mark_scanned()
    feed(detector, with_hand(maze_frame()), times=5)
    feed(detector, maze_frame(), times=HAND_EXIT_CHECKS + 1)
    detector.set_maze(EXAMPLE_MAZE)
    clock.now_s += variables.get("edit_clear_time_s") * 2
    assert feed(detector, maze_frame()).is_rescan_due is True
