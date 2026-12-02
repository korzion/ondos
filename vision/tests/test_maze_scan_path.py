"""Unit tests for MazeScanPath: two scans, the match with the maze files and the maze_id rules (IF-04, 5.5)."""
from __future__ import annotations

import dataclasses
import logging
import time

import pytest

from shared import topics as T
from shared.mazes.maze_grid import WALL_E, WALL_S, WALL_W
from vision.maze_reader import REASON_EXIT_HIDDEN, MazeReader
from vision.maze_scan_path import (
    MAX_MARKED_DIFFERENCES,
    NO_MAZE_MATCH,
    REASON_PLATE_NOT_LEVEL,
    REASON_SCAN_DIFFERS,
    SOURCE_FILE_CHECKED,
    SOURCE_SCAN,
    MazeScanPath,
    differing_walls,
    load_maze_files,
    nearest_file_differences,
)
from vision.tests.maze_layouts import GRID, StubCalibrator, all_mazes, scene
from vision.vision_variables import VisionVariables

MAZES = all_mazes()
CLOCK_S = time.mktime((2026, 12, 4, 14, 5, 0, 0, 0, -1))  # local time 2026-12-04 14:05:00
SCAN_ID_AT_CLOCK = "scan-20261204-140500"


def new_reader() -> MazeReader:
    return MazeReader(GRID, VisionVariables.load(), StubCalibrator())


def new_path(maze_files_dir, is_plate_level=lambda: True) -> MazeScanPath:
    return MazeScanPath(new_reader(), is_plate_level, maze_files_dir, clock=lambda: CLOCK_S)


def save_files(folder, mazes) -> None:
    for maze in mazes:
        maze.save(str(folder / f"{maze.maze_id}.json"))


def with_one_wall_moved(maze, row: int = 3, col: int = 3):
    walls = [list(flags) for flags in maze.walls]
    walls[row][col] ^= WALL_E
    walls[row][col + 1] ^= WALL_W
    return dataclasses.replace(maze, walls=tuple(tuple(flags) for flags in walls))


def scan_twice(path: MazeScanPath, first_image, second_image=None):
    path.start()
    assert path.feed(first_image) is None  # the first scan alone ends nothing
    return path.feed(first_image if second_image is None else second_image)


def test_two_equal_scans_of_a_file_maze_give_the_file(tmp_path):
    save_files(tmp_path, MAZES)
    outcome = scan_twice(new_path(tmp_path), scene(MAZES[2]))
    assert (outcome.reason, outcome.source, outcome.maze_match) == (None, SOURCE_FILE_CHECKED, MAZES[2].maze_id)
    assert outcome.maze.maze_id == MAZES[2].maze_id
    assert outcome.maze.start_cell == MAZES[2].start_cell  # from the file: there is no start marker


def test_a_layout_that_matches_no_file_gets_a_scan_id(tmp_path):
    save_files(tmp_path, MAZES)
    changed = with_one_wall_moved(MAZES[2])
    outcome = scan_twice(new_path(tmp_path), scene(changed))
    assert (outcome.source, outcome.maze_match, outcome.maze.maze_id) == (SOURCE_SCAN, NO_MAZE_MATCH, SCAN_ID_AT_CLOCK)
    assert outcome.maze.walls == changed.walls
    assert outcome.maze.start_cell is None


def test_without_maze_files_every_layout_is_a_scan(tmp_path):
    outcome = scan_twice(new_path(tmp_path), scene(MAZES[0]))
    assert (outcome.source, outcome.maze.maze_id) == (SOURCE_SCAN, SCAN_ID_AT_CLOCK)


def test_two_different_scans_are_not_published(tmp_path):
    outcome = scan_twice(new_path(tmp_path), scene(MAZES[0]), scene(with_one_wall_moved(MAZES[0])))
    assert (outcome.maze, outcome.reason) == (None, REASON_SCAN_DIFFERS)


@pytest.mark.parametrize("hidden_on_frame", [1, 2])
def test_a_failed_scan_ends_the_path_with_its_reason(tmp_path, hidden_on_frame):
    maze = MAZES[0]
    visible, hidden = scene(maze), scene(maze, ball_mm=(maze.exit_x_mm, maze.exit_y_mm))
    path = new_path(tmp_path)
    path.start()
    first = path.feed(hidden if hidden_on_frame == 1 else visible)
    outcome = first if hidden_on_frame == 1 else path.feed(hidden)
    assert (outcome.maze, outcome.reason) == (None, REASON_EXIT_HIDDEN)
    assert not path.is_running


def test_a_plate_that_is_not_level_is_not_scanned(tmp_path):
    path = new_path(tmp_path, is_plate_level=lambda: False)
    path.start()
    outcome = path.feed(scene(MAZES[0]))
    assert (outcome.maze, outcome.reason) == (None, REASON_PLATE_NOT_LEVEL)


def test_an_unchanged_layout_keeps_its_maze_id(tmp_path):
    path = new_path(tmp_path)
    first = scan_twice(path, scene(MAZES[0]))
    later = scan_twice(path, scene(MAZES[0]))
    assert later.maze.maze_id == first.maze.maze_id == path.current_maze.maze_id


def test_every_changed_layout_gets_a_new_id_also_in_the_same_second(tmp_path):
    """IF-04: a confirmed changed layout gets a new immutable maze_id, also when it is an earlier layout again."""
    path = new_path(tmp_path)
    layouts = [MAZES[0], with_one_wall_moved(MAZES[0]), MAZES[0]]
    ids = [scan_twice(path, scene(layout)).maze.maze_id for layout in layouts]
    assert ids == [SCAN_ID_AT_CLOCK, f"{SCAN_ID_AT_CLOCK}-2", f"{SCAN_ID_AT_CLOCK}-3"]


def test_a_cancelled_scan_ends_without_an_outcome_and_starts_again_from_the_first_scan(tmp_path):
    path = new_path(tmp_path)
    path.start()
    assert path.feed(scene(MAZES[0])) is None  # the first of two scans
    path.cancel()
    assert not path.is_running and path.feed(scene(MAZES[0])) is None
    outcome = scan_twice(path, scene(MAZES[0]))  # start() again: two new scans are needed
    assert outcome.maze is not None


def test_feed_without_start_does_nothing(tmp_path):
    path = new_path(tmp_path)
    assert path.feed(scene(MAZES[0])) is None
    assert not path.is_running


def test_unreadable_and_invalid_maze_files_are_skipped(tmp_path, caplog):
    save_files(tmp_path, MAZES[:2])
    (tmp_path / "broken.json").write_text("{ not json", encoding="utf-8")
    walls = [list(flags) for flags in MAZES[2].walls]
    walls[0][0] &= ~WALL_S  # the outer border of cell (0, 0) is open: the maze is not valid
    open_border = dataclasses.replace(MAZES[2], maze_id="open-border", walls=tuple(tuple(f) for f in walls))
    open_border.save(str(tmp_path / "open-border.json"))
    with caplog.at_level(logging.WARNING):
        loaded = load_maze_files(tmp_path)
    assert [maze.maze_id for maze in loaded] == [MAZES[0].maze_id, MAZES[1].maze_id]
    assert "broken.json" in caplog.text and "open-border.json" in caplog.text


def test_outcome_values_are_the_interface_values():
    assert {SOURCE_FILE_CHECKED, SOURCE_SCAN} <= set(T.MAZE_SOURCE_VALUES)
    assert {REASON_PLATE_NOT_LEVEL, REASON_SCAN_DIFFERS} <= set(T.EDIT_REASON_VALUES)


# ------------------------------------------------------------ differing walls (#52)
def test_a_scan_with_one_moved_wall_names_that_wall_against_its_file(tmp_path):
    save_files(tmp_path, MAZES)
    outcome = scan_twice(new_path(tmp_path), scene(with_one_wall_moved(MAZES[2], row=3, col=3)))
    assert outcome.source == SOURCE_SCAN
    assert outcome.differing_walls == (((3, 3), "e"),)


def test_a_scan_that_matches_its_file_has_no_differing_walls(tmp_path):
    save_files(tmp_path, MAZES)
    assert scan_twice(new_path(tmp_path), scene(MAZES[2])).differing_walls == ()


def test_without_maze_files_there_are_no_differing_walls(tmp_path):
    assert scan_twice(new_path(tmp_path), scene(with_one_wall_moved(MAZES[0]))).differing_walls == ()


def test_differing_walls_names_each_inner_edge_once_by_its_n_or_e_side():
    moved_twice = with_one_wall_moved(with_one_wall_moved(MAZES[0], row=1, col=1), row=5, col=2)
    assert differing_walls(MAZES[0], moved_twice) == (((1, 1), "e"), ((5, 2), "e"))
    assert differing_walls(moved_twice, MAZES[0]) == (((1, 1), "e"), ((5, 2), "e"))


def test_the_nearest_file_is_taken():
    changed = with_one_wall_moved(MAZES[4])
    assert nearest_file_differences(changed, MAZES) == (((3, 3), "e"),)


def test_a_layout_far_from_every_file_is_another_maze_without_marked_walls():
    """The team mazes differ from each other by 40 walls or more."""
    others = [maze for maze in MAZES if maze is not MAZES[0]]
    assert min(len(differing_walls(MAZES[0], other)) for other in others) > MAX_MARKED_DIFFERENCES
    assert nearest_file_differences(MAZES[0], others) == ()


def test_a_file_with_another_exit_cell_is_not_the_nearest():
    other_exit = dataclasses.replace(MAZES[0], maze_id="other-exit", exit_cell=(7, 7))
    assert nearest_file_differences(with_one_wall_moved(MAZES[0]), [other_exit]) == ()
