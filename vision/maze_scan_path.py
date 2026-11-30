"""MazeScanPath: the one scan path of read_maze and of the automatic rescan (section 5.5: "same scan and same checks").

It runs over a few frames: level check, a scan on this frame, a scan on the next one, the two must agree, then
the match with the maze files and the maze_id. VisionNode starts it, feeds it frames and publishes the outcome
(vision/maze, plan/distance_map); EditDetector's flow (#50) sets vision/edit_state from it.

ASSUMPTION (#48): not in the C.5 table; the steps are agreed in #48 and #50.
"""
from __future__ import annotations

import dataclasses
import logging
import time
from collections.abc import Callable
from dataclasses import dataclass
from pathlib import Path

import numpy as np

import shared.mazes
from shared.bus import now_s
from shared.interfaces import ValidationError
from shared.mazes import MazeGrid
from shared.mazes.maze_grid import WALL_E, WALL_N, Cell
from vision.maze_reader import MazeReader, is_same_layout

log = logging.getLogger(__name__)

REASON_PLATE_NOT_LEVEL = "plate_not_level"
REASON_SCAN_DIFFERS = "scan_differs"
SOURCE_FILE_CHECKED = "file_checked"  # vision/maze source: a maze file confirmed by the scan (IF-04)
SOURCE_SCAN = "scan"
NO_MAZE_MATCH = "none"  # vision/status maze_match when no file matches
SCANS_TO_AGREE = 2  # IF-04: "two scans in a row agree"
DEFAULT_MAZE_FILES_DIR = Path(shared.mazes.__file__).resolve().parent
MAZE_FILE_PATTERN = "*.json"
SCAN_ID_PREFIX = "scan-"  # IF-04: maze_id "from the maze file, or scan-<time>"
SCAN_ID_TIME_FORMAT = "%Y%m%d-%H%M%S"  # ASSUMPTION (#48): the same form as game_id (D4)
FIRST_ID_SUFFIX = 2  # scan-<time>-2, -3 … when a new layout comes in the same second
# ASSUMPTION (#52): IF-04 marks "the differing walls" of a scan that differs from "the matching file", but does not
# say which file that is. It is the file with the same grid and exit cell and the fewest differing inner walls, when
# they are at most this many; a layout farther from every file is another maze, not a changed one. STARTING VALUE.
MAX_MARKED_DIFFERENCES = 6
# Each inner edge once: the N side of a cell (not on the last row) and its E side (not on the last column).
INNER_EDGE_SIDES = (("n", WALL_N, 1, 0), ("e", WALL_E, 0, 1))

DifferingWall = tuple[Cell, str]  # (cell, side "n" or "e"): an inner edge whose wall differs


@dataclass(frozen=True)
class ScanOutcome:
    """The end of a scan: a maze to publish, or the reason why there is none (an edit_state reason, IF-04)."""

    maze: MazeGrid | None
    source: str | None
    maze_match: str
    reason: str | None
    differing_walls: tuple[DifferingWall, ...] = ()  # against the nearest maze file, for vision/image (#52)


class MazeScanPath:
    """Takes two scans on consecutive frames, checks that they agree and gives the maze its id."""

    def __init__(self, reader: MazeReader, maze_files_dir: Path = DEFAULT_MAZE_FILES_DIR,
                 is_plate_level: Callable[[], bool] | None = None, clock: Callable[[], float] = now_s) -> None:
        self._reader = reader
        self._maze_files_dir = Path(maze_files_dir)
        self._is_plate_level = is_plate_level
        self._clock = clock
        self._is_running = False
        self._scans: list[MazeGrid] = []
        self._maze_files: list[MazeGrid] = []
        self._current_maze: MazeGrid | None = None
        self._issued_ids: set[str] = set()
        self._has_warned_no_level_check = False

    @property
    def is_running(self) -> bool:
        return self._is_running

    @property
    def current_maze(self) -> MazeGrid | None:
        """The last maze this path gave out; a new scan with the same layout keeps its maze_id."""
        return self._current_maze

    def start(self) -> None:
        """Begin a scan; the maze files are read again, so a new file counts from the next scan on."""
        self._maze_files = load_maze_files(self._maze_files_dir)
        self._scans = []
        self._is_running = True

    def feed(self, frame: np.ndarray) -> ScanOutcome | None:
        """Use one frame of a running scan; the outcome once the scan has ended, else None."""
        if not self._is_running:
            return None
        if not self._scans and not self._plate_is_level():
            return self._failed(REASON_PLATE_NOT_LEVEL)
        scan = self._reader.scan(frame)
        if scan is None:
            return self._failed(self._reader.last_failure_reason)
        self._scans.append(scan)
        if len(self._scans) < SCANS_TO_AGREE:
            return None
        if not is_same_layout(self._scans[0], scan):
            return self._failed(REASON_SCAN_DIFFERS)
        return self._succeeded(scan)

    def _plate_is_level(self) -> bool:
        if self._is_plate_level is not None:
            return self._is_plate_level()
        if not self._has_warned_no_level_check:
            # ASSUMPTION (#48): the plate tilt from the markers (plate_tilt_deg) is not in BoardCalibrator yet;
            # until it is, the scan does not check the 1° limit of IF-04.
            log.warning("the plate level is not checked before a scan yet (plate_tilt_deg is missing)")
            self._has_warned_no_level_check = True
        return True

    def _failed(self, reason: str | None) -> ScanOutcome:
        self._is_running = False
        log.warning("maze scan failed: %s", reason)
        return ScanOutcome(maze=None, source=None, maze_match=NO_MAZE_MATCH, reason=reason)

    def _succeeded(self, scan: MazeGrid) -> ScanOutcome:
        self._is_running = False
        matched = self._reader.match(scan, self._maze_files)
        if matched is not None:
            outcome = ScanOutcome(maze=matched, source=SOURCE_FILE_CHECKED, maze_match=matched.maze_id, reason=None)
        else:
            maze = dataclasses.replace(scan, maze_id=self._scan_maze_id(scan))
            outcome = ScanOutcome(maze=maze, source=SOURCE_SCAN, maze_match=NO_MAZE_MATCH, reason=None,
                                  differing_walls=nearest_file_differences(scan, self._maze_files))
        self._current_maze = outcome.maze
        self._issued_ids.add(outcome.maze.maze_id)
        return outcome

    def _scan_maze_id(self, scan: MazeGrid) -> str:
        """The current maze_id for the same layout, else a new one that was never given out (IF-04: immutable)."""
        if self._current_maze is not None and is_same_layout(self._current_maze, scan):
            return self._current_maze.maze_id
        base_id = SCAN_ID_PREFIX + time.strftime(SCAN_ID_TIME_FORMAT, time.localtime(self._clock()))
        maze_id, suffix = base_id, FIRST_ID_SUFFIX
        while maze_id in self._issued_ids:
            maze_id, suffix = f"{base_id}-{suffix}", suffix + 1
        return maze_id


def nearest_file_differences(scan: MazeGrid, files: list[MazeGrid]) -> tuple[DifferingWall, ...]:
    """The differing walls against the nearest maze file with the same grid and exit cell; () when no file is near
    enough (MAX_MARKED_DIFFERENCES)."""
    candidates = [differing_walls(scan, maze_file) for maze_file in files if _has_same_grid_and_exit(scan, maze_file)]
    nearest = min(candidates, key=len, default=())
    return nearest if len(nearest) <= MAX_MARKED_DIFFERENCES else ()


def differing_walls(first: MazeGrid, second: MazeGrid) -> tuple[DifferingWall, ...]:
    """The inner edges with a wall in one maze and none in the other (the grids must be the same)."""
    differences = []
    for row in range(first.rows):
        for col in range(first.cols):
            for side, flag, row_step, col_step in INNER_EDGE_SIDES:
                is_inner = row + row_step < first.rows and col + col_step < first.cols
                if is_inner and (first.walls[row][col] ^ second.walls[row][col]) & flag:
                    differences.append(((row, col), side))
    return tuple(differences)


def _has_same_grid_and_exit(first: MazeGrid, second: MazeGrid) -> bool:
    return (first.rows, first.cols, first.cell_size_mm, first.origin_x_mm, first.origin_y_mm, first.exit_cell) == (
        second.rows, second.cols, second.cell_size_mm, second.origin_x_mm, second.origin_y_mm, second.exit_cell)


def load_maze_files(maze_files_dir: Path) -> list[MazeGrid]:
    """The valid maze files of a folder; a file that cannot be loaded or is not valid is skipped with a warning."""
    mazes = []
    for path in sorted(Path(maze_files_dir).glob(MAZE_FILE_PATTERN)):
        try:
            maze = MazeGrid.load(str(path))
        except (OSError, ValueError, ValidationError) as error:
            log.warning("maze file %s skipped: %s", path, error)
            continue
        if not maze.validate():
            log.warning("maze file %s skipped: not a valid maze", path)
            continue
        mazes.append(maze)
    return mazes
