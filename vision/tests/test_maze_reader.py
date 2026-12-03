"""Unit tests for MazeReader on synthetic top-down images of the team's six mazes (stub calibrator)."""
from __future__ import annotations

import dataclasses

import pytest

from shared import topics as T
from shared.mazes.maze_grid import WALL_E, WALL_N, WALL_S, WALL_W
from vision.maze_reader import REASON_EXIT_HIDDEN, REASON_MARKERS_HIDDEN, REASON_SCAN_INVALID, MazeReader
from vision.tests.maze_layouts import (
    BALL_HSV,
    BALL_HSV_PAST_ZERO,
    GRID,
    StubCalibrator,
    all_mazes,
    image_size_px,
    maze_from_text,
    scene,
    LAYOUTS,
)
from vision.vision_variables import VisionVariables

EXIT_CENTRE_TOLERANCE_MM = 1.0
CAMERA_HEIGHT_MM = 400.0
LOW_CAMERA_HEIGHT_MM = 250.0  # wall tops on the outer lines are seen 3 mm out: more than the band without parallax
NOISE_SIGMA = 6.0
MAZES = all_mazes()


def reader(calibrator: StubCalibrator | None = None, variables: VisionVariables | None = None) -> MazeReader:
    """A MazeReader with the default control variables of config/variables.json."""
    return MazeReader(GRID, variables or VisionVariables.load(), calibrator or StubCalibrator())


def assert_reads(expected, scanned) -> None:
    assert scanned is not None
    assert scanned.walls == expected.walls
    assert scanned.exit_cell == expected.exit_cell
    assert (scanned.exit_x_mm, scanned.exit_y_mm) == pytest.approx(
        (expected.exit_x_mm, expected.exit_y_mm), abs=EXIT_CENTRE_TOLERANCE_MM)


@pytest.mark.parametrize("maze", MAZES, ids=[maze.maze_id for maze in MAZES])
def test_each_maze_is_read_exactly(maze):
    maze_reader = reader()
    assert_reads(maze, maze_reader.scan(scene(maze)))
    assert maze_reader.last_failure_reason is None


@pytest.mark.parametrize("maze", MAZES, ids=[maze.maze_id for maze in MAZES])
def test_wall_tops_seen_further_out_and_camera_noise(maze):
    """The camera above the board centre sees the wall tops shifted outward (parallax)."""
    image = scene(maze, camera_height_mm=CAMERA_HEIGHT_MM, noise_sigma=NOISE_SIGMA)
    assert_reads(maze, reader(StubCalibrator(camera_height_mm=CAMERA_HEIGHT_MM)).scan(image))


@pytest.mark.parametrize("maze", MAZES, ids=[maze.maze_id for maze in MAZES])
def test_wall_tops_of_a_low_camera_are_found_with_the_measured_height(maze):
    image = scene(maze, camera_height_mm=LOW_CAMERA_HEIGHT_MM)
    assert_reads(maze, reader(StubCalibrator(camera_height_mm=LOW_CAMERA_HEIGHT_MM)).scan(image))


def test_parallax_before_calibrate_camera_uses_the_fallback_height():
    maze = MAZES[0]
    image = scene(maze, camera_height_mm=CAMERA_HEIGHT_MM)
    assert_reads(maze, reader(StubCalibrator(camera_height_mm=None)).scan(image))


def test_scanned_maze_has_the_grid_numbers_and_no_start_cell():
    scanned = reader().scan(scene(MAZES[0]))
    assert (scanned.rows, scanned.cols, scanned.cell_size_mm) == (GRID.rows, GRID.cols, GRID.cell_size_mm)
    assert (scanned.origin_x_mm, scanned.origin_y_mm) == (GRID.origin_x_mm, GRID.origin_y_mm)
    assert (scanned.wall_thickness_mm, scanned.wall_height_mm) == (GRID.wall_thickness_mm, GRID.wall_height_mm)
    assert scanned.exit_radius_mm == GRID.exit_marker_side_mm / 2
    assert scanned.start_cell is None  # no start marker on the plate: it comes from a matching file
    assert scanned.validate()


def test_ball_diameter_comes_from_the_variable_at_scan_time():
    variables = VisionVariables.load()
    variables.apply({"ball_diameter_mm": 12.5})
    assert reader(variables=variables).scan(scene(MAZES[0])).ball_diameter_mm == 12.5


@pytest.mark.parametrize("ball_hsv", [BALL_HSV, BALL_HSV_PAST_ZERO], ids=["hue-below-179", "hue-past-0"])
def test_a_bright_red_ball_on_an_open_edge_is_not_a_wall(ball_hsv):
    """The light red ball is as bright as a wall; only its colour keeps the open edge under it open.

    The default red range wraps through 179 to 0, so both ends of red are the ball."""
    maze = MAZES[1]
    row, col = next((row, col) for row in range(maze.rows) for col in range(maze.cols - 1)
                    if not maze.walls[row][col] & WALL_E)
    x_mm = maze.origin_x_mm + (col + 1) * maze.cell_size_mm  # on the open edge itself
    y_mm = maze.origin_y_mm + (row + 0.5) * maze.cell_size_mm
    assert_reads(maze, reader().scan(scene(maze, ball_mm=(x_mm, y_mm), ball_hsv=ball_hsv)))


def test_a_plate_without_inner_walls_reads_no_walls_from_noise():
    """With no white wall to split from the floor, the camera noise alone must not become walls."""
    maze = MAZES[0]
    open_room = dataclasses.replace(maze, walls=tuple(
        tuple(maze.walls[row][col] & _border_mask(row, col, maze) for col in range(maze.cols))
        for row in range(maze.rows)))
    assert_reads(open_room, reader().scan(scene(open_room, noise_sigma=NOISE_SIGMA)))


def _border_mask(row: int, col: int, maze) -> int:
    """The flags of the perimeter only (every inner edge open)."""
    mask = 0
    mask |= WALL_S if row == 0 else 0
    mask |= WALL_N if row == maze.rows - 1 else 0
    mask |= WALL_W if col == 0 else 0
    mask |= WALL_E if col == maze.cols - 1 else 0
    return mask


def test_ball_on_the_exit_marker_hides_the_exit():
    maze = MAZES[0]
    maze_reader = reader()
    assert maze_reader.scan(scene(maze, ball_mm=(maze.exit_x_mm, maze.exit_y_mm))) is None
    assert maze_reader.last_failure_reason == REASON_EXIT_HIDDEN


def test_a_missing_exit_marker_is_hidden():
    maze_reader = reader()
    assert maze_reader.scan(scene(MAZES[0], exit_side_mm=2.0)) is None
    assert maze_reader.last_failure_reason == REASON_EXIT_HIDDEN


def test_no_scan_without_the_markers():
    maze_reader = reader(StubCalibrator(is_calibrated=False))
    assert maze_reader.scan(scene(MAZES[0])) is None
    assert maze_reader.last_failure_reason == REASON_MARKERS_HIDDEN


def test_an_exit_marker_outside_the_grid_is_not_valid():
    maze_reader = reader()
    assert maze_reader.scan(scene(MAZES[0], exit_mm=(125.0, 0.0))) is None  # on the plate, outside the 8 x 8 grid
    assert maze_reader.last_failure_reason == REASON_SCAN_INVALID


def test_a_moved_wall_is_read_as_moved():
    maze = MAZES[2]
    row, col = next((row, col) for row in range(maze.rows) for col in range(maze.cols - 1)
                    if maze.walls[row][col] & WALL_E)
    walls = [list(flags) for flags in maze.walls]
    walls[row][col] &= ~WALL_E
    walls[row][col + 1] &= ~WALL_W
    moved = dataclasses.replace(maze, walls=tuple(tuple(flags) for flags in walls))
    assert_reads(moved, reader().scan(scene(moved)))


def test_match_finds_the_file_of_the_same_layout():
    scanned = reader().scan(scene(MAZES[3]))
    matched = reader().match(scanned, MAZES)
    assert matched.maze_id == MAZES[3].maze_id
    assert matched.start_cell == MAZES[3].start_cell
    assert matched.ball_diameter_mm == scanned.ball_diameter_mm


def test_match_gives_none_for_a_changed_layout():
    maze = MAZES[3]
    walls = [list(flags) for flags in maze.walls]
    walls[3][3] ^= WALL_E
    walls[3][4] ^= WALL_W
    changed = dataclasses.replace(maze, walls=tuple(tuple(flags) for flags in walls))
    assert reader().match(changed, MAZES) is None


def test_failure_reasons_are_edit_state_reasons():
    assert {REASON_MARKERS_HIDDEN, REASON_EXIT_HIDDEN, REASON_SCAN_INVALID} <= set(T.EDIT_REASON_VALUES)


def test_layouts_and_scan_size_agree():
    """The test images have the size MazeReader asks rectify() for (2 px per mm over the plate)."""
    assert image_size_px() == (600, 600)
    assert maze_from_text("maze-1", LAYOUTS["maze-1"]) == MAZES[0]
